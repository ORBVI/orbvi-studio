#include "orbvi_studio/bridge_health_ticker.hpp"

#include <atomic>
#include <chrono>
#include <cstdlib>
#include <iostream>
#include <string>
#include <thread>

namespace {

using namespace std::chrono_literals;

void Expect(bool condition, const std::string& message) {
  if (!condition) {
    std::cerr << "FAIL: " << message << '\n';
    std::exit(1);
  }
}

void TestPublishesWhileCallerIsBlocked() {
  std::atomic_int publishes{0};
  orbvi_studio::BridgeHealthTicker ticker(40ms);
  ticker.Start([&publishes]() { publishes.fetch_add(1); });
  Expect(ticker.running(), "ticker should report running after Start");

  // Simulate a blocking PollOnce()/SDK connect timeout on the caller thread.
  std::this_thread::sleep_for(150ms);
  const auto count = publishes.load();
  ticker.Stop();

  Expect(
      count >= 3,
      "health ticks must continue while PollOnce is blocked, got " +
          std::to_string(count));
  Expect(!ticker.running(), "ticker should not report running after Stop");
}

void TestStopDoesNotWaitForFullInterval() {
  orbvi_studio::BridgeHealthTicker ticker(500ms);
  ticker.Start([]() {});
  const auto started = std::chrono::steady_clock::now();
  ticker.Stop();
  const auto elapsed = std::chrono::steady_clock::now() - started;
  Expect(
      elapsed < 200ms,
      "Stop should interrupt the heartbeat wait instead of blocking for the "
      "full interval");
}

}  // namespace

int main() {
  TestPublishesWhileCallerIsBlocked();
  TestStopDoesNotWaitForFullInterval();
  return 0;
}
