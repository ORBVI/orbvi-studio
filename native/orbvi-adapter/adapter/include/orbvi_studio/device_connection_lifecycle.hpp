#pragma once

#include <chrono>
#include <cstdint>
#include <string>

#include "orbvi_studio/device_connection.hpp"

namespace orbvi_studio {

struct ReconnectPolicy {
  std::chrono::milliseconds initial_delay{1000};
  std::chrono::milliseconds maximum_delay{10000};
  std::uint32_t maximum_attempts{3};  // Includes the first connection attempt.
};

class DeviceConnectionLifecycle {
 public:
  using Clock = std::chrono::steady_clock;
  using TimePoint = Clock::time_point;

  explicit DeviceConnectionLifecycle(
      DeviceEndpoint endpoint,
      ReconnectPolicy policy = {});

  void RequestConnect(
      std::string request_id,
      DeviceEndpoint endpoint,
      TimePoint now);
  void RequestDisconnect(std::string request_id);
  void RecordPollFailure(
      std::string error,
      TimePoint now,
      std::string error_code = {});
  void RecordPollSuccess(std::string message, std::string error_code = {});
  // Returns true when a scheduled retry starts and its state should be published.
  bool BeginRetry();

  bool polling_enabled() const;
  bool poll_due(TimePoint now) const;
  const DeviceEndpoint& endpoint() const;
  const std::string& state() const;
  std::uint32_t retry_attempt() const;
  DeviceConnectionStatus Status(std::uint64_t timestamp_ns) const;

 private:
  void ResetRetry(TimePoint now);

  DeviceEndpoint endpoint_;
  ReconnectPolicy policy_;
  std::string request_id_ = "startup";
  std::string state_ = "connecting";
  std::string message_;
  std::string error_code_;
  bool polling_enabled_ = true;
  std::uint32_t retry_attempt_ = 0;
  std::chrono::milliseconds retry_delay_{0};
  TimePoint next_poll_{};
};

}  // namespace orbvi_studio
