#pragma once

#include <atomic>
#include <chrono>
#include <functional>
#include <thread>

namespace orbvi_studio {

// Publishes /orbvi/bridge/health on its own cadence so SDK PollOnce()
// timeouts cannot starve the panel's 3s liveness watchdog.
class BridgeHealthTicker {
 public:
  using Clock = std::chrono::steady_clock;
  static constexpr std::chrono::milliseconds kDefaultInterval{500};
  static constexpr std::chrono::milliseconds kWaitSlice{50};

  explicit BridgeHealthTicker(
      std::chrono::milliseconds interval = kDefaultInterval);
  BridgeHealthTicker(const BridgeHealthTicker&) = delete;
  BridgeHealthTicker& operator=(const BridgeHealthTicker&) = delete;
  ~BridgeHealthTicker();

  void Start(std::function<void()> publish);
  void Stop();
  bool running() const;

 private:
  void WaitUntilNextTick(Clock::time_point deadline);

  std::chrono::milliseconds interval_;
  std::atomic_bool stop_{true};
  std::thread worker_;
};

}  // namespace orbvi_studio
