#pragma once

#include <cstdint>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_set>

#include "orbvi_studio/model.hpp"

namespace orbvi_studio {
inline constexpr char kRecordingCommandTopic[] = "/orbvi/bridge/recording";
inline constexpr char kRecordingCommandSchema[] = "orbvi.RecordingCommand";
inline constexpr char kRecordingStatusTopic[] = "/orbvi/bridge/recording/status";
inline constexpr char kRecordingStatusSchema[] = "orbvi.RecordingStatus";

struct RecordingCommand {
  std::string action;
  std::string request_id;
  std::string path;
};
struct RecordingCommandResult {
  bool ok = false;
  RecordingCommand value;
  std::string error;
};
struct RecordingStatus {
  std::string request_id;
  std::string state = "idle";
  std::string path;
  std::string message;
  std::string error_code;
  std::uint64_t timestamp_ns = 0;
  std::uint64_t received_frames = 0, image_messages = 0, imu_messages = 0;
  std::uint64_t dropped_frames = 0, invalid_frames = 0, sdk_receive_drops = 0;
  std::uint64_t reconnects = 0, quality_events = 0, bytes_written = 0;
  std::uint64_t queued_bytes = 0, peak_queued_bytes = 0;
  bool active = false, ready = false, complete = false;
  std::string last_error;
};
RecordingCommandResult ParseRecordingCommand(const std::string& payload);
EncodedMessage EncodeRecordingStatus(const RecordingStatus& status);

class RecordingCommandInbox {
 public:
  bool RegisterChannel(std::uint32_t client, std::uint32_t channel,
                       std::string_view topic, std::string_view schema,
                       std::string_view encoding);
  void UnregisterChannel(std::uint32_t client, std::uint32_t channel);
  void ReceiveMessage(std::uint32_t client, std::uint32_t channel,
                      std::string_view payload);
  std::optional<RecordingCommandResult> TakeLatest();
 private:
  static std::uint64_t Key(std::uint32_t client, std::uint32_t channel);
  std::mutex mutex_;
  std::unordered_set<std::uint64_t> channels_;
  std::optional<RecordingCommandResult> latest_;
};
}  // namespace orbvi_studio
