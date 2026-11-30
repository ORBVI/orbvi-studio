#include "orbvi_studio/recording_session.hpp"

#include <chrono>
#include <filesystem>

namespace orbvi_studio {
bool RecordingRequiresStream(DeviceTransport transport, orbvi_sdk::StreamId stream) {
  return stream == orbvi_sdk::StreamId::RawFisheye ||
         (transport != DeviceTransport::Uvc && stream == orbvi_sdk::StreamId::Imu);
}

namespace {
std::uint64_t Now() {
  return std::chrono::duration_cast<std::chrono::nanoseconds>(
      std::chrono::system_clock::now().time_since_epoch()).count();
}

bool HasRawAtlasCalibration(const orbvi_sdk::MetadataMap& metadata) {
  const auto version = metadata.find("calibration_version");
  const auto hash = metadata.find("calibration_hash");
  if (version == metadata.end() || hash == metadata.end()) return false;
  if (!version->second.empty() && !hash->second.empty()) return true;

  const auto status = metadata.find("calibration_status");
  return version->second.empty() && hash->second.empty() &&
         status != metadata.end() &&
         (status->second == "MISSING" || status->second == "not_applied");
}
}  // namespace
void RecordingSession::CopyStats(RecordingStatus* status) const {
  if (!recorder_) return;
  const auto s = recorder_->stats();
  status->received_frames = s.received_frames + rejected_calibration_frames_;
  status->image_messages = s.image_messages;
  status->imu_messages = s.imu_messages;
  status->dropped_frames = s.dropped_frames;
  status->invalid_frames = s.invalid_frames + rejected_calibration_frames_;
  status->sdk_receive_drops = s.sdk_receive_drops;
  status->reconnects = s.reconnects;
  status->quality_events = s.quality_events;
  status->bytes_written = s.bytes_written;
  status->queued_bytes = s.queued_bytes;
  status->peak_queued_bytes = s.peak_queued_bytes;
  status->active = s.active;
  status->ready = s.ready;
  status->complete = s.complete;
  if (!s.last_error.empty()) status->last_error = s.last_error;
}
RecordingStatus RecordingSession::Start(const RecordingCommand& command,
                                        const DeviceEndpoint& endpoint) {
  std::lock_guard<std::mutex> lock(mutex_);
  if (recorder_) {
    auto rejected = status_;
    rejected.request_id = command.request_id;
    rejected.state = "error";
    rejected.message = "已有录包任务正在进行，请先停止";
    rejected.error_code = "RECORDING_BUSY";
    rejected.timestamp_ns = Now();
    return rejected;
  }
  status_ = {};
  rejected_calibration_frames_ = 0;
  status_.request_id = command.request_id;
  status_.path = command.path;
  status_.timestamp_ns = Now();
  auto fail = [&](const std::string& code, const std::string& message) {
    status_.state = "error";
    status_.error_code = code;
    status_.message = message;
    return status_;
  };
  const std::filesystem::path path(command.path);
  if (!path.is_absolute() || path.extension() != ".mcap" ||
      path.filename() == ".mcap")
    return fail("INVALID_PATH", "请输入本地绝对路径，文件名须以 .mcap 结尾");
  std::error_code error;
  if (std::filesystem::exists(path, error) || error)
    return fail("FILE_EXISTS", error ? error.message() : "目标文件已存在，不会覆盖");
  if (!path.parent_path().empty())
    std::filesystem::create_directories(path.parent_path(), error);
  if (error) return fail("PATH_IO_ERROR", "无法创建录包目录：" + error.message());
  orbvi_sdk::McapRecordingOptions options;
  options.path = command.path;
  const auto mode = endpoint.transport == DeviceTransport::Uvc
      ? orbvi_sdk::McapRecordingMode::ImagesOnly
      : orbvi_sdk::McapRecordingMode::ImagesAndImu;
  // UVC-only has no frozen product identity. Its recorder product is an
  // explicit user declaration, never inferred from an atlas layout/platform.
  auto product = orbvi_sdk::McapRecordingProduct::Auto;
  orbvi_sdk::MetadataMap snapshots;
  if (endpoint.transport == DeviceTransport::Uvc) {
    if (endpoint.uvc_product == "4v-lite") {
      product = orbvi_sdk::McapRecordingProduct::FourVLite;
    } else if (endpoint.uvc_product == "4p") {
      product = orbvi_sdk::McapRecordingProduct::FourP;
    } else {
      return fail("INVALID_PRODUCT", "UVC 录包需要显式选择 4V Lite 或 4P 产品");
    }
    snapshots["studio_product_identity_source"] = "user_selected_unverified";
    snapshots["studio_selected_product"] = endpoint.uvc_product;
  }
  // Open uses the bridge's existing SDK subscriptions; Start would subscribe twice.
  auto opened = orbvi_sdk::McapRecorder::Open(options, snapshots, mode, product);
  if (!opened.ok())
    return fail(orbvi_sdk::ToString(opened.error().code), opened.error().message);
  recorder_.emplace(std::move(opened.value()));
  uvc_only_ = endpoint.transport == DeviceTransport::Uvc;
  status_.state = "recording";
  status_.message = "SDK 正在录包；文件完成后写入指定路径";
  CopyStats(&status_);
  return status_;
}
RecordingStatus RecordingSession::Stop(const std::string& request_id) {
  std::lock_guard<std::mutex> lock(mutex_);
  if (!recorder_) {
    auto rejected = status_;
    rejected.request_id = request_id;
    rejected.state = "error";
    rejected.message = "当前没有录包任务";
    rejected.error_code = "NOT_RECORDING";
    rejected.timestamp_ns = Now();
    return rejected;
  }
  status_.request_id = request_id;
  status_.state = "stopping";
  auto stopped = recorder_->stop();
  CopyStats(&status_);
  recorder_.reset();
  status_.timestamp_ns = Now();
  if (!stopped.ok() || !status_.complete) {
    status_.state = "error";
    status_.error_code = stopped.ok() ? "RECORDING_INCOMPLETE"
                                      : orbvi_sdk::ToString(stopped.error().code);
    status_.message = stopped.ok() ? "录包未完成，未生成最终文件"
                                   : stopped.error().message;
  } else {
    status_.state = "completed";
    status_.message = "录包已保存到本地指定路径";
  }
  return status_;
}
RecordingStatus RecordingSession::Status() const {
  std::lock_guard<std::mutex> lock(mutex_);
  auto status = status_;
  status.timestamp_ns = Now();
  CopyStats(&status);
  if (recorder_ && !status.last_error.empty()) {
    status.message = "录制警告：" + status.last_error;
  }
  return status;
}
RecordingStatus RecordingSession::StopInterrupted(const std::string& request_id) {
  Stop(request_id);
  std::lock_guard<std::mutex> lock(mutex_);
  status_.state = "error";
  status_.error_code = "STREAM_RECOVERY_INTERRUPTED";
  status_.message = "数据流异常，录制已中断；请检查已保存文件后重新录制";
  return status_;
}
void RecordingSession::Record(const orbvi_sdk::FrameDelivery& delivery) {
  std::lock_guard<std::mutex> lock(mutex_);
  if (recorder_) {
    const auto& frame = delivery.frame;
    std::optional<orbvi_sdk::FrameDelivery> uncalibrated_uvc;
    // Current UVC-only deliveries contain no calibration references, whereas
    // McapRecorder's public validation requires an explicit uncalibrated raw
    // declaration. Adapt only that absence; never repair partial/contradictory
    // metadata, assign device identity, or mutate the live SDK delivery.
    if (uvc_only_ && frame.peer_contract == orbvi_sdk::PeerContract::Current &&
        frame.header.stream_id == orbvi_sdk::StreamId::RawFisheye &&
        frame.header.format == orbvi_sdk::FrameFormat::RawAtlasMjpeg &&
        frame.metadata.count("calibration_version") == 0 &&
        frame.metadata.count("calibration_hash") == 0 &&
        frame.metadata.count("calibration_status") == 0) {
      uncalibrated_uvc = delivery;
      auto& metadata = uncalibrated_uvc->frame.metadata;
      metadata["calibration_version"] = "";
      metadata["calibration_hash"] = "";
      metadata["calibration_status"] = "not_applied";
    }
    const auto& candidate = uncalibrated_uvc ? *uncalibrated_uvc : delivery;
    if (frame.peer_contract == orbvi_sdk::PeerContract::Current &&
        frame.header.stream_id == orbvi_sdk::StreamId::RawFisheye &&
        frame.header.format == orbvi_sdk::FrameFormat::RawAtlasMjpeg &&
        !HasRawAtlasCalibration(candidate.frame.metadata)) {
      ++rejected_calibration_frames_;
      status_.last_error = "Raw Atlas 标定元数据不完整";
      status_.error_code = orbvi_sdk::ToString(orbvi_sdk::SdkErrorCode::MetadataMismatch);
      return;
    }
    const auto result = recorder_->record(candidate);
    if (!result.ok()) {
      status_.last_error = result.error().message;
      status_.error_code = orbvi_sdk::ToString(result.error().code);
    }
  }
}
bool RecordingSession::active() const {
  std::lock_guard<std::mutex> lock(mutex_);
  return recorder_.has_value();
}
}  // namespace orbvi_studio
