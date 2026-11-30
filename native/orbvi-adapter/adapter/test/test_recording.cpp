#include "orbvi_studio/recording.hpp"
#include "orbvi_studio/recording_session.hpp"
#include "orbvi_sdk/mcap_reading.hpp"
#include "orbvi_sdk/frame.hpp"
#include "orbvi_sdk/raw_atlas_contract.hpp"
#include <fstream>
#include <iterator>
#include <cstring>
#include <vector>
#include <filesystem>
#include <chrono>
#include <iostream>

void Check(bool ok, const char* message) {
  if (!ok) { std::cerr << message << '\n'; std::exit(1); }
}

// A 16x16 neutral JPEG fixture. The SDK consumes the original compressed payload.
constexpr std::uint8_t kJpeg[] = {
    0xff, 0xd8, 0xff, 0xfe, 0x00, 0x10, 0x4c, 0x61, 0x76, 0x63, 0x36, 0x32,
    0x2e, 0x31, 0x31, 0x2e, 0x31, 0x30, 0x30, 0x00, 0xff, 0xdb, 0x00, 0x43,
    0x00, 0x08, 0x04, 0x04, 0x04, 0x04, 0x04, 0x05, 0x05, 0x05, 0x05, 0x05,
    0x05, 0x06, 0x06, 0x06, 0x06, 0x06, 0x06, 0x06, 0x06, 0x06, 0x06, 0x06,
    0x06, 0x06, 0x07, 0x07, 0x07, 0x08, 0x08, 0x08, 0x07, 0x07, 0x07, 0x06,
    0x06, 0x07, 0x07, 0x08, 0x08, 0x08, 0x08, 0x09, 0x09, 0x09, 0x08, 0x08,
    0x08, 0x08, 0x09, 0x09, 0x0a, 0x0a, 0x0a, 0x0c, 0x0c, 0x0b, 0x0b, 0x0e,
    0x0e, 0x0e, 0x11, 0x11, 0x14, 0xff, 0xc4, 0x00, 0x4b, 0x00, 0x01, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x01, 0x01, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x01, 0x10, 0x01,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x11, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xff, 0xc0,
    0x00, 0x11, 0x08, 0x00, 0x10, 0x00, 0x10, 0x03, 0x01, 0x12, 0x00, 0x02,
    0x12, 0x00, 0x03, 0x12, 0x00, 0xff, 0xda, 0x00, 0x0c, 0x03, 0x01, 0x00,
    0x02, 0x11, 0x03, 0x11, 0x00, 0x3f, 0x00, 0x08, 0x20, 0x00, 0x0f, 0xff,
    0xd9,
};
orbvi_sdk::FrameDelivery Image(const std::string& id, const std::string& model) {
  orbvi_sdk::FrameDelivery delivery;
  auto& frame = delivery.frame;
  frame.header.stream_id = orbvi_sdk::StreamId::RawFisheye;
  frame.header.format = orbvi_sdk::FrameFormat::FisheyeMjpeg;
  frame.header.compression = orbvi_sdk::Compression::Jpeg;
  frame.header.timestamp_ns = 1'750'000'000'000'000'000ULL;
  frame.frame_id = "orbvi/raw/" + id;
  frame.payload.assign(std::begin(kJpeg), std::end(kJpeg));
  frame.metadata = {{"timestamp_ns", std::to_string(frame.header.timestamp_ns)},
                    {"frame_id", frame.frame_id},
                    {"format", orbvi_sdk::ToString(frame.header.format)},
                    {"compression", orbvi_sdk::ToString(frame.header.compression)},
                    {"payload_size", std::to_string(frame.payload.size())},
                    {"payload_offset", "0"}, {"width", "16"}, {"height", "16"},
                    {"stride", "48"}, {"timestamp_domain", "realtime"},
                    {"camera_id", id}, {"sdk_device_model", model},
                    {"calibration_version", ""}, {"calibration_hash", ""},
                    {"calibration_status", "MISSING"}};
  return delivery;
}
orbvi_sdk::FrameDelivery Imu() {
  orbvi_sdk::FrameDelivery delivery;
  auto& frame = delivery.frame;
  frame.header.stream_id = orbvi_sdk::StreamId::Imu;
  frame.header.format = orbvi_sdk::FrameFormat::ImuSample;
  frame.header.compression = orbvi_sdk::Compression::None;
  frame.header.timestamp_ns = 1'750'000'000'000'000'001ULL;
  frame.frame_id = "imu_link";
  for (int index = 0; index < 37; ++index) {
    const double value = index == 3 ? 1.0 : 0.0;
    std::uint64_t bits = 0;
    std::memcpy(&bits, &value, sizeof(bits));
    for (int byte = 0; byte < 8; ++byte)
      frame.payload.push_back(static_cast<std::uint8_t>(bits >> (8 * byte)));
  }
  frame.metadata = {{"timestamp_ns", std::to_string(frame.header.timestamp_ns)},
                    {"frame_id", frame.frame_id},
                    {"format", orbvi_sdk::ToString(frame.header.format)},
                    {"compression", orbvi_sdk::ToString(frame.header.compression)},
                    {"payload_size", std::to_string(frame.payload.size())},
                    {"payload_layout", "orbvi.protocol.v1.TimedImuSample:v1"},
                    {"accel_unit", "m/s^2"}, {"gyro_unit", "rad/s"},
                    {"time_synced", "false"}, {"ptp_synced", "false"}};
  return delivery;
}
orbvi_sdk::FrameDelivery UvcAtlas(const std::string& product) {
  std::ifstream input(std::string(ORBVI_STUDIO_TEST_FIXTURE_DIR) +
                      "/raw_atlas_2560x2176.jpg", std::ios::binary);
  Check(input.good(), "UVC Raw Atlas fixture must exist");
  orbvi_sdk::FrameDelivery delivery;
  auto& frame = delivery.frame;
  frame.header.stream_id = orbvi_sdk::StreamId::RawFisheye;
  frame.header.format = orbvi_sdk::FrameFormat::RawAtlasMjpeg;
  frame.header.compression = orbvi_sdk::Compression::Mjpeg;
  frame.header.timestamp_ns = 1'750'000'000'000'000'000ULL;
  frame.frame_id = "orbvi/uvc/raw_fisheye";
  frame.payload.assign(std::istreambuf_iterator<char>(input), {});
  // Deliberately no sdk_device_model: a UVC-only session has no control identity.
  frame.metadata = {
      {"layout", product == "4p" ? orbvi_sdk::kFourPRawAtlasLayout
                                : orbvi_sdk::kRawAtlasLayout},
      {"width", "2560"}, {"height", "2176"},
      {"payload_size", std::to_string(frame.payload.size())},
      {"timestamp_ns", std::to_string(frame.header.timestamp_ns)},
      {"frame_id", frame.frame_id},
      {"format", orbvi_sdk::ToString(frame.header.format)},
      {"compression", orbvi_sdk::ToString(frame.header.compression)},
      {"payload_offset", "0"}, {"stride", "7680"},
      {"timestamp_domain", "realtime"},
      {"timestamp_sync_status", "unsynced"}, {"camera_sync_status", "synchronized"},
      {"camera_group_atomic", "true"},
      {"camera_ids", product == "4p" ? "0,1,2,3" : "1,0,3,2"},
      {"timestamp_source", "v4l2_buffer"}, {"sync_status", "unsynced"},
  };
  return delivery;
}

void CheckCompleteRecording(const std::filesystem::path& path,
                            orbvi_studio::DeviceTransport transport,
                            const std::string& uvc_product = "4v-lite") {
  orbvi_studio::RecordingSession session;
  orbvi_studio::DeviceEndpoint endpoint;
  endpoint.transport = transport;
  endpoint.uvc_product = uvc_product;
  const auto started = session.Start({"start", "test", path.string()}, endpoint);
  Check(started.state == "recording", "recorder starts");
  if (transport == orbvi_studio::DeviceTransport::Uvc) {
    const auto atlas = UvcAtlas(uvc_product);
    session.Record(atlas);
    Check(atlas.frame.metadata.count("calibration_version") == 0 &&
              atlas.frame.metadata.count("calibration_status") == 0 &&
              atlas.frame.metadata.count("sdk_device_model") == 0,
          "recording must not mutate calibration or product identity of SDK input");
  } else if (transport == orbvi_studio::DeviceTransport::Bulk) {
    for (const auto* camera : {"1", "0", "3", "2"}) session.Record(Image(camera, "orbvi-4v-lite"));
  } else {
    for (const auto* camera : {"3", "2", "4", "5"}) session.Record(Image(camera, "orbvi-4v"));
  }
  if (transport != orbvi_studio::DeviceTransport::Uvc) session.Record(Imu());
  const auto stopped = session.Stop("stop");
  if (stopped.state != "completed") std::cerr << stopped.message << '\n';
  Check(stopped.state == "completed" && stopped.complete, "complete SDK recording");
  Check(stopped.image_messages == 4, "four recorded images");
  Check(stopped.imu_messages == (transport != orbvi_studio::DeviceTransport::Uvc ? 1U : 0U), "IMU mode");
  Check(std::filesystem::exists(path), "bag at requested local path");
  auto reader = orbvi_sdk::McapReader::Open(path.string());
  Check(reader.ok(), "bag openable by SDK");
  std::size_t images = 0, imus = 0;
  for (;;) {
    auto next = reader.value().next();
    Check(next.ok(), "read SDK bag message");
    if (!next.value()) break;
    images += std::holds_alternative<orbvi_sdk::McapCompressedImage>(next.value()->data);
    imus += std::holds_alternative<orbvi_sdk::McapImu>(next.value()->data);
  }
  const auto info = reader.value().info();
  Check(info.complete, "bag complete per SDK reader");
  const auto session_metadata = info.metadata.find("orbvi.session");
  Check(session_metadata != info.metadata.end(), "bag session metadata");
  Check(session_metadata->second.at("recording_mode") ==
            (transport == orbvi_studio::DeviceTransport::Uvc
                ? "images_only" : "images_and_imu"), "bag recording mode");
  if (transport == orbvi_studio::DeviceTransport::Uvc) {
    Check(session_metadata->second.at("studio_product_identity_source") ==
              "user_selected_unverified", "UVC identity must remain unverified in bag");
    Check(session_metadata->second.at("studio_selected_product") == uvc_product,
          "bag preserves the explicit user-selected UVC product");
  } else {
    Check(session_metadata->second.count("studio_product_identity_source") == 0,
          "network recording must not claim user-selected UVC provenance");
  }
  Check(images == 4 && imus == stopped.imu_messages, "bag contents");
  if (transport == orbvi_studio::DeviceTransport::Uvc) {
    Check(reader.value().rewind().ok(), "rewind UVC bag");
    auto sdk_frame = reader.value().nextSdkFrame();
    Check(sdk_frame.ok() && sdk_frame.value().has_value(), "SDK frame restored from UVC bag");
    const auto& metadata = sdk_frame.value()->metadata;
    Check(metadata.at("calibration_version").empty() &&
              metadata.at("calibration_hash").empty() &&
              metadata.at("calibration_status") == "not_applied",
          "recorded raw image must explicitly carry no applied calibration");
    Check(metadata.count("sdk_device_model") == 0,
          "UVC recorded SDK frame must not contain invented device identity");
  }
}

void CheckInvalidCalibrationIsNotRepaired(const std::filesystem::path& path,
                                         orbvi_studio::DeviceTransport transport) {
  orbvi_studio::RecordingSession session;
  orbvi_studio::DeviceEndpoint endpoint;
  endpoint.transport = transport;
  Check(session.Start({"start", "invalid-calibration", path.string()}, endpoint).state ==
            "recording", "open invalid calibration test recording");
  auto atlas = UvcAtlas("4v-lite");
  if (transport == orbvi_studio::DeviceTransport::Uvc) {
    // Partial metadata must not be treated as identity-free uncalibrated input.
    atlas.frame.metadata["calibration_version"] = "sdk-provided-reference";
    atlas.frame.metadata["calibration_status"] = "READY";
  }
  session.Record(atlas);
  const auto stopped = session.Stop("stop-invalid-calibration");
  Check(stopped.state == "error" && !stopped.complete,
        "malformed calibration metadata must be rejected without repair");
  Check(!std::filesystem::exists(path), "invalid input must not publish a final bag");
  if (transport == orbvi_studio::DeviceTransport::Uvc) {
    Check(atlas.frame.metadata.at("calibration_version") == "sdk-provided-reference" &&
              atlas.frame.metadata.at("calibration_status") == "READY" &&
              atlas.frame.metadata.count("calibration_hash") == 0,
          "existing SDK calibration fields must remain untouched");
  }
}

int main() {
  using namespace orbvi_studio;
  const auto valid = ParseRecordingCommand("  {\"action\":\"start\",\"request_id\":\"r1\",\"path\":\"/tmp/orbvi-test.mcap\"} ");
  Check(valid.ok && valid.value.path == "/tmp/orbvi-test.mcap", "valid recording command");
  Check(!ParseRecordingCommand("{\"message\":\"\\\"action\\\":\\\"start\\\"\",\"request_id\":\"r1\"}").ok, "keys in values rejected");
  Check(!ParseRecordingCommand("{\"action\":\"start\",\"action\":\"stop\",\"request_id\":\"r1\"}").ok, "duplicate keys rejected");
  Check(!ParseRecordingCommand("{\"action\":\"start\",\"request_id\":\"r1\",\"path\":\"relative.mcap\"}").ok, "relative path rejected");
  RecordingCommandInbox inbox;
  Check(inbox.RegisterChannel(1, 2, kRecordingCommandTopic, kRecordingCommandSchema, "json"), "registered command channel");
  inbox.ReceiveMessage(1, 2, "{\"action\":\"stop\",\"request_id\":\"r2\"}");
  Check(inbox.TakeLatest()->value.request_id == "r2", "inbox receives command");
  Check(!inbox.TakeLatest(), "inbox consumes command once");
  const auto root = std::filesystem::temp_directory_path() / ("orbvi-recording-test-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
  std::filesystem::create_directories(root);
  RecordingSession session;
  DeviceEndpoint uvc_endpoint;
  uvc_endpoint.transport = DeviceTransport::Uvc;
  uvc_endpoint.uvc_product = "4v-lite";
  auto invalid = session.Start({"start", "r1", "relative.mcap"}, uvc_endpoint);
  Check(invalid.state == "error" && invalid.error_code == "INVALID_PATH", "session rejects relative path");
  auto started = session.Start({"start", "r2", (root / "capture.mcap").string()}, uvc_endpoint);
  Check(started.state == "recording", "SDK recorder opens local path");
  Check(session.active(), "recording session active");
  const auto stop = session.Stop("r3");
  Check(stop.state == "error" && !stop.complete, "empty recording must not report a completed bag");
  Check(!std::filesystem::exists(root / "capture.mcap"), "failed recording must not publish final bag");
  CheckCompleteRecording(root / "uvc.mcap", DeviceTransport::Uvc);
  CheckCompleteRecording(root / "ports.mcap", DeviceTransport::Uvc, "4p");
  CheckCompleteRecording(root / "network.mcap", DeviceTransport::Network);
  CheckCompleteRecording(root / "bulk.mcap", DeviceTransport::Bulk);
  for (auto transport : {DeviceTransport::Network, DeviceTransport::Bulk, DeviceTransport::Uvc}) {
    Check(RecordingRequiresStream(transport, orbvi_sdk::StreamId::RawFisheye),
          "recording retains raw images without GUI demand");
    Check(RecordingRequiresStream(transport, orbvi_sdk::StreamId::Imu) ==
              (transport != DeviceTransport::Uvc), "Full Bulk recording retains IMU, UVC does not");
    Check(!RecordingRequiresStream(transport, orbvi_sdk::StreamId::VioPose),
          "do not silently extend recording scope");
  }
  uvc_endpoint.uvc_product = "unknown";
  const auto unknown_product = session.Start(
      {"start", "invalid-product", (root / "unknown.mcap").string()}, uvc_endpoint);
  Check(unknown_product.error_code == "INVALID_PRODUCT" && !session.active(),
        "unknown UVC products must fail without guessing a recorder product");
  Check(!std::filesystem::exists(root / "unknown.mcap.partial"),
        "invalid product must not open a partial bag");
  CheckInvalidCalibrationIsNotRepaired(root / "invalid-uvc.mcap", DeviceTransport::Uvc);
  CheckInvalidCalibrationIsNotRepaired(root / "invalid-network.mcap", DeviceTransport::Network);
  uvc_endpoint.uvc_product = "4v-lite";
  auto interrupted_start = session.Start(
      {"start", "interrupted", (root / "interrupted.mcap").string()}, uvc_endpoint);
  Check(interrupted_start.state == "recording", "interrupted recording starts");
  const auto interrupted = session.StopInterrupted("recovery");
  Check(interrupted.state == "error" && interrupted.error_code == "STREAM_RECOVERY_INTERRUPTED" &&
            !session.active(), "stream recovery reports an interrupted recording");
  Check(session.Status().state == "error" &&
            session.Status().error_code == "STREAM_RECOVERY_INTERRUPTED",
        "interruption survives subsequent status publications");
  std::filesystem::remove_all(root);
}
