#include "orbvi_studio/bridge_health_ticker.hpp"

#include <algorithm>
#include <utility>

namespace orbvi_studio {

BridgeHealthTicker::BridgeHealthTicker(std::chrono::milliseconds interval)
    : interval_(interval <= std::chrono::milliseconds::zero()
                    ? kDefaultInterval
                    : interval) {}

BridgeHealthTicker::~BridgeHealthTicker() {
  Stop();
}

void BridgeHealthTicker::Start(std::function<void()> publish) {
  Stop();
  if (!publish) {
    return;
  }
  stop_.store(false, std::memory_order_release);
  worker_ = std::thread([this, publish = std::move(publish)]() {
    publish();
    while (!stop_.load(std::memory_order_acquire)) {
      const auto deadline = Clock::now() + interval_;
      WaitUntilNextTick(deadline);
      if (stop_.load(std::memory_order_acquire)) {
        break;
      }
      publish();
    }
  });
}

void BridgeHealthTicker::Stop() {
  stop_.store(true, std::memory_order_release);
  if (worker_.joinable()) {
    worker_.join();
  }
}

bool BridgeHealthTicker::running() const {
  return !stop_.load(std::memory_order_acquire);
}

void BridgeHealthTicker::WaitUntilNextTick(Clock::time_point deadline) {
  while (!stop_.load(std::memory_order_acquire)) {
    const auto now = Clock::now();
    if (now >= deadline) {
      return;
    }
    auto remaining = std::chrono::duration_cast<std::chrono::milliseconds>(
        deadline - now);
    if (remaining <= std::chrono::milliseconds::zero()) {
      return;
    }
    std::this_thread::sleep_for(std::min(kWaitSlice, remaining));
  }
}

}  // namespace orbvi_studio
