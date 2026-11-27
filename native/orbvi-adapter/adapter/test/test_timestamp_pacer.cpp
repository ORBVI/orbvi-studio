#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "orbvi_studio/timestamp_pacer.hpp"

namespace {

using namespace std::chrono_literals;

void Expect(bool condition, const std::string& message) {
  if (!condition) {
    std::cerr << message << '\n';
    std::exit(1);
  }
}

void TestBurstInputIsPublishedAtSourceCadenceWithoutBlockingProducer() {
  std::mutex mutex;
  std::condition_variable condition;
  std::vector<int> values;
  std::vector<std::chrono::steady_clock::time_point> publish_times;

  const auto start = std::chrono::steady_clock::now();
  orbvi_studio::TimestampPacer<int> pacer(
      {60ms, 8},
      [&](int&& value) {
        std::lock_guard<std::mutex> lock(mutex);
        values.push_back(value);
        publish_times.push_back(std::chrono::steady_clock::now());
        condition.notify_all();
        if (value == 0) {
          std::this_thread::sleep_for(120ms);
        }
      });

  constexpr std::uint64_t kSourceStartNs = 1'000'000'000ULL;
  const auto enqueue_start = std::chrono::steady_clock::now();
  for (int index = 0; index < 4; ++index) {
    Expect(
        pacer.Enqueue(
            kSourceStartNs + static_cast<std::uint64_t>(index) * 50'000'000ULL,
            index),
        "strictly increasing timestamps should be accepted");
  }
  const auto enqueue_elapsed =
      std::chrono::steady_clock::now() - enqueue_start;
  Expect(
      enqueue_elapsed < 20ms,
      "enqueue must not pace or block the SDK receive thread");

  {
    std::unique_lock<std::mutex> lock(mutex);
    Expect(
        condition.wait_for(lock, 800ms, [&]() { return values.size() == 4; }),
        "all queued values should be published");
  }

  Expect(values == std::vector<int>({0, 1, 2, 3}), "publish order changed");
  Expect(
      publish_times.front() - start >= 45ms,
      "initial latency should buffer transport jitter");
  for (std::size_t index = 1; index < publish_times.size(); ++index) {
    const auto interval = publish_times[index] - publish_times[index - 1];
    Expect(
        interval >= 44ms,
        "late publication exceeded the bounded 10 percent catch-up");
  }
  const auto stats = pacer.stats();
  Expect(stats.startup_discarded == 0, "unexpected startup discard");
  Expect(stats.dropped == 0, "unexpected queue drop");
  Expect(stats.rejected == 0, "unexpected timestamp rejection");
}

void TestQueueIsBoundedAndTimestampsFailClosed() {
  std::mutex mutex;
  std::condition_variable condition;
  std::vector<int> values;
  std::vector<std::chrono::steady_clock::time_point> publish_times;
  const auto start = std::chrono::steady_clock::now();
  orbvi_studio::TimestampPacer<int> pacer(
      {120ms, 2},
      [&](int&& value) {
        std::lock_guard<std::mutex> lock(mutex);
        values.push_back(value);
        publish_times.push_back(std::chrono::steady_clock::now());
        condition.notify_all();
      });

  Expect(pacer.Enqueue(1'000'000'000ULL, 1), "first value rejected");
  std::this_thread::sleep_for(10ms);
  Expect(pacer.Enqueue(1'060'000'000ULL, 2), "second value rejected");
  Expect(pacer.Enqueue(1'120'000'000ULL, 3), "third value rejected");
  Expect(pacer.Enqueue(1'180'000'000ULL, 4), "fourth value rejected");
  Expect(
      !pacer.Enqueue(1'180'000'000ULL, 5),
      "duplicate timestamp must fail closed");

  {
    std::unique_lock<std::mutex> lock(mutex);
    Expect(
        condition.wait_for(lock, 500ms, [&]() { return values.size() == 2; }),
        "bounded queue should publish retained values");
  }
  Expect(values == std::vector<int>({3, 4}), "queue did not drop the oldest value");
  Expect(
      publish_times.front() - start < 210ms,
      "dropping pre-roll frames must re-anchor display latency");
  const auto stats = pacer.stats();
  Expect(
      stats.startup_discarded == 2,
      "pre-roll queue overflow was not classified as startup discard");
  Expect(stats.dropped == 0, "pre-roll discard was misclassified as steady drop");
  Expect(stats.rejected == 1, "invalid timestamp was not counted");
}

void TestSteadyQueueOverflowRemainsVisibleAsDrop() {
  std::mutex mutex;
  std::condition_variable condition;
  bool first_publish_started = false;
  bool release_first_publish = false;
  std::vector<int> values;
  orbvi_studio::TimestampPacer<int> pacer(
      {0ms, 2},
      [&](int&& value) {
        std::unique_lock<std::mutex> lock(mutex);
        values.push_back(value);
        if (value == 1) {
          first_publish_started = true;
          condition.notify_all();
          condition.wait(lock, [&]() { return release_first_publish; });
        }
        condition.notify_all();
      });

  Expect(pacer.Enqueue(1'000'000'000ULL, 1), "first value rejected");
  {
    std::unique_lock<std::mutex> lock(mutex);
    Expect(
        condition.wait_for(lock, 200ms, [&]() { return first_publish_started; }),
        "first steady-state publish did not start");
  }

  Expect(pacer.Enqueue(1'050'000'000ULL, 2), "second value rejected");
  Expect(pacer.Enqueue(1'100'000'000ULL, 3), "third value rejected");
  Expect(pacer.Enqueue(1'150'000'000ULL, 4), "fourth value rejected");

  {
    std::lock_guard<std::mutex> lock(mutex);
    release_first_publish = true;
  }
  condition.notify_all();
  {
    std::unique_lock<std::mutex> lock(mutex);
    Expect(
        condition.wait_for(lock, 400ms, [&]() { return values.size() == 3; }),
        "retained steady-state values were not published");
  }

  Expect(values == std::vector<int>({1, 3, 4}), "steady overflow retained wrong values");
  const auto stats = pacer.stats();
  Expect(stats.startup_discarded == 0, "steady overflow was misclassified as startup");
  Expect(stats.dropped == 1, "steady queue overflow was not counted as a drop");
  Expect(stats.rejected == 0, "unexpected timestamp rejection");
}

}  // namespace

int main() {
  TestBurstInputIsPublishedAtSourceCadenceWithoutBlockingProducer();
  TestQueueIsBoundedAndTimestampsFailClosed();
  TestSteadyQueueOverflowRemainsVisibleAsDrop();
  return 0;
}
