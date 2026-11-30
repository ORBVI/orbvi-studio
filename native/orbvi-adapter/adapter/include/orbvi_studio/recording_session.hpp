#pragma once
#include <mutex>
#include <optional>
#include <string>
#include "orbvi_studio/recording.hpp"
#include "orbvi_studio/device_connection.hpp"
#include "orbvi_sdk/mcap_recording.hpp"

namespace orbvi_studio {
// Recording owns these subscriptions even when no GUI panel requests them.
bool RecordingRequiresStream(DeviceTransport transport, orbvi_sdk::StreamId stream);

class RecordingSession {
 public:
  RecordingStatus Start(const RecordingCommand& command, const DeviceEndpoint& endpoint);
  RecordingStatus Stop(const std::string& request_id);
  RecordingStatus StopInterrupted(const std::string& request_id);
  RecordingStatus Status() const;
  void Record(const orbvi_sdk::FrameDelivery& delivery);
  bool active() const;
 private:
  void CopyStats(RecordingStatus* status) const;
  mutable std::mutex mutex_;
  std::optional<orbvi_sdk::McapRecorder> recorder_;
  RecordingStatus status_;
  std::uint64_t rejected_calibration_frames_ = 0;
  bool uvc_only_ = false;
};
}  // namespace orbvi_studio
