#pragma once

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>
#include <mutex>
#include <optional>
#include <thread>
#include <utility>

namespace orbvi_studio {

struct TimestampPacerConfig {
  std::chrono::milliseconds latency{0};
  std::size_t max_queue_depth = 8;
  std::chrono::microseconds phase{0};
};

struct TimestampPacerStats {
  std::uint64_t startup_discarded = 0;
  std::uint64_t dropped = 0;
  std::uint64_t rejected = 0;
};

template <typename Value>
class TimestampPacer {
 public:
  using Clock = std::chrono::steady_clock;
  using Publish = std::function<void(Value&&)>;

  TimestampPacer(TimestampPacerConfig config, Publish publish)
      : config_(std::move(config)), publish_(std::move(publish)) {
    if (config_.latency < std::chrono::milliseconds::zero()) {
      config_.latency = std::chrono::milliseconds::zero();
    }
    config_.max_queue_depth =
        std::max<std::size_t>(1, config_.max_queue_depth);
    worker_ = std::thread([this]() { Run(); });
  }

  ~TimestampPacer() {
    {
      std::lock_guard<std::mutex> lock(mutex_);
      stopping_ = true;
      queue_.clear();
    }
    condition_.notify_all();
    if (worker_.joinable()) {
      worker_.join();
    }
  }

  TimestampPacer(const TimestampPacer&) = delete;
  TimestampPacer& operator=(const TimestampPacer&) = delete;

  bool Enqueue(std::uint64_t source_timestamp_ns, Value value) {
    const auto arrival = Clock::now();
    {
      std::lock_guard<std::mutex> lock(mutex_);
      if (stopping_ || source_timestamp_ns == 0 ||
          (last_enqueued_source_ns_.has_value() &&
           source_timestamp_ns <= *last_enqueued_source_ns_)) {
        rejected_.fetch_add(1, std::memory_order_relaxed);
        return false;
      }
      if (last_enqueued_source_ns_.has_value()) {
        last_source_delta_ns_ =
            source_timestamp_ns - *last_enqueued_source_ns_;
      }
      last_enqueued_source_ns_ = source_timestamp_ns;
      if (queue_.size() >= config_.max_queue_depth) {
        queue_.pop_front();
        reanchor_pending_ = true;
        if (last_published_source_ns_.has_value()) {
          dropped_.fetch_add(1, std::memory_order_relaxed);
        } else {
          startup_discarded_.fetch_add(1, std::memory_order_relaxed);
        }
      }
      queue_.push_back(Item{
          source_timestamp_ns,
          arrival,
          std::move(value),
      });
    }
    condition_.notify_one();
    return true;
  }

  TimestampPacerStats stats() const {
    return {
        startup_discarded_.load(std::memory_order_relaxed),
        dropped_.load(std::memory_order_relaxed),
        rejected_.load(std::memory_order_relaxed),
    };
  }

 private:
  struct Item {
    std::uint64_t source_timestamp_ns = 0;
    Clock::time_point arrival;
    Value value;
  };

  static std::chrono::nanoseconds CatchUpSpacing(
      std::uint64_t source_delta_ns) {
    return std::chrono::nanoseconds(
        source_delta_ns - source_delta_ns / 10);
  }

  Clock::time_point Deadline(const Item& item) {
    if (reanchor_pending_) {
      source_anchor_ns_ = item.source_timestamp_ns;
      if (last_published_source_ns_.has_value() &&
          last_publish_time_.has_value() &&
          last_source_delta_ns_.has_value()) {
        deadline_anchor_ = std::max(
            Clock::now(),
            *last_publish_time_ +
                std::chrono::duration_cast<Clock::duration>(
                    CatchUpSpacing(*last_source_delta_ns_)));
      } else {
        deadline_anchor_ =
            item.arrival + config_.latency + config_.phase;
      }
      reanchor_pending_ = false;
      return *deadline_anchor_;
    }
    if (!source_anchor_ns_.has_value() ||
        (!last_published_source_ns_.has_value() &&
         item.source_timestamp_ns != *source_anchor_ns_)) {
      source_anchor_ns_ = item.source_timestamp_ns;
      deadline_anchor_ =
          item.arrival + config_.latency + config_.phase;
    }

    auto deadline = *deadline_anchor_ +
        std::chrono::duration_cast<Clock::duration>(
            std::chrono::nanoseconds(
                item.source_timestamp_ns - *source_anchor_ns_));
    if (last_published_source_ns_.has_value() &&
        last_publish_time_.has_value()) {
      const auto source_delta =
          item.source_timestamp_ns - *last_published_source_ns_;
      const auto minimum_deadline = *last_publish_time_ +
          std::chrono::duration_cast<Clock::duration>(
              CatchUpSpacing(source_delta));
      deadline = std::max(deadline, minimum_deadline);
    }
    return deadline;
  }

  void Run() {
    while (true) {
      std::unique_lock<std::mutex> lock(mutex_);
      condition_.wait(lock, [this]() { return stopping_ || !queue_.empty(); });
      if (stopping_) {
        return;
      }

      const auto source_timestamp_ns = queue_.front().source_timestamp_ns;
      const auto deadline = Deadline(queue_.front());
      const auto now = Clock::now();
      if (now < deadline) {
        condition_.wait_until(lock, deadline, [this, source_timestamp_ns]() {
          return stopping_ || queue_.empty() ||
              queue_.front().source_timestamp_ns != source_timestamp_ns;
        });
        continue;
      }

      auto item = std::move(queue_.front());
      queue_.pop_front();
      last_published_source_ns_ = item.source_timestamp_ns;
      last_publish_time_ = Clock::now();
      lock.unlock();
      publish_(std::move(item.value));
    }
  }

  TimestampPacerConfig config_;
  Publish publish_;
  mutable std::mutex mutex_;
  std::condition_variable condition_;
  std::deque<Item> queue_;
  std::thread worker_;
  bool stopping_ = false;
  bool reanchor_pending_ = false;
  std::optional<std::uint64_t> last_enqueued_source_ns_;
  std::optional<std::uint64_t> last_source_delta_ns_;
  std::optional<std::uint64_t> source_anchor_ns_;
  std::optional<Clock::time_point> deadline_anchor_;
  std::optional<std::uint64_t> last_published_source_ns_;
  std::optional<Clock::time_point> last_publish_time_;
  std::atomic_uint64_t startup_discarded_{0};
  std::atomic_uint64_t dropped_{0};
  std::atomic_uint64_t rejected_{0};
};

}  // namespace orbvi_studio
