#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <optional>
#include <string>
#include <unordered_map>
#include <unordered_set>

namespace orbvi_studio {

enum class StreamDemand : std::size_t {
  RawFisheye = 0,
  RectifiedFisheye,
  Imu,
  LidarPointCloud,
  RegisteredCloud,
  LidarImu,
  PredictedPose,
  OptimizedPose,
  PanoDisplay,
  BevDisplay,
  Disparity,
  Depth,
  Count,
};

std::optional<StreamDemand> StreamDemandForTopic(const std::string& topic);

class StreamDemandTracker {
 public:
  void RegisterChannel(std::uint64_t channel_id, std::string topic);
  void Subscribe(std::uint64_t channel_id, std::uint32_t client_id);
  void Unsubscribe(std::uint64_t channel_id, std::uint32_t client_id);
  void ClearSubscriptions();

  bool IsRequested(StreamDemand stream) const;
  bool IsTopicRequested(const std::string& topic) const;
  std::size_t SubscriberCount(StreamDemand stream) const;

 private:
  struct ChannelDemand {
    std::string topic;
    std::optional<StreamDemand> stream;
    std::unordered_set<std::uint32_t> subscriber_client_ids;
  };

  static constexpr std::size_t kStreamCount =
      static_cast<std::size_t>(StreamDemand::Count);

  mutable std::mutex mutex_;
  std::unordered_map<std::uint64_t, ChannelDemand> channels_;
  std::unordered_map<std::string, std::size_t> topic_subscriber_counts_;
  std::array<std::size_t, kStreamCount> subscriber_counts_{};
};

}  // namespace orbvi_studio
