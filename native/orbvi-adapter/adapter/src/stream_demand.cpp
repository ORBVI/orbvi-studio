#include "orbvi_studio/stream_demand.hpp"

#include <utility>

namespace orbvi_studio {

namespace {

bool StartsWith(const std::string& value, const char* prefix) {
  return value.rfind(prefix, 0) == 0;
}

std::size_t ToIndex(StreamDemand stream) {
  return static_cast<std::size_t>(stream);
}

}  // namespace

std::optional<StreamDemand> StreamDemandForTopic(const std::string& topic) {
  if (StartsWith(topic, "/orbvi/raw/")) {
    return StreamDemand::RawFisheye;
  }
  if (StartsWith(topic, "/orbvi/rectified/")) {
    return StreamDemand::RectifiedFisheye;
  }
  if (topic == "/orbvi/imu/data") {
    return StreamDemand::Imu;
  }
  if (topic == "/orbvi/lidar/points") {
    return StreamDemand::LidarPointCloud;
  }
  if (topic == "/orbvi/lidar/registered/points") {
    return StreamDemand::RegisteredCloud;
  }
  if (topic == "/orbvi/lidar/imu") {
    return StreamDemand::LidarImu;
  }
  if (StartsWith(topic, "/orbvi/vio/propagated/")) {
    return StreamDemand::PredictedPose;
  }
  if (StartsWith(topic, "/orbvi/vio/optimized/")) {
    return StreamDemand::OptimizedPose;
  }
  if (topic == "/orbvi/panorama/image/compressed") {
    return StreamDemand::PanoDisplay;
  }
  if (topic == "/orbvi/bev/image/compressed") {
    return StreamDemand::BevDisplay;
  }
  if (topic == "/orbvi/disparity/image" ||
      topic == "/orbvi/disparity/front/image" ||
      topic == "/orbvi/disparity/right/image" ||
      topic == "/orbvi/disparity/rear/image" ||
      topic == "/orbvi/disparity/left/image") {
    return StreamDemand::Disparity;
  }
  if (topic == "/orbvi/depth/points" ||
      topic == "/orbvi/depth/image" ||
      topic == "/orbvi/depth/front/image" ||
      topic == "/orbvi/depth/right/image" ||
      topic == "/orbvi/depth/rear/image" ||
      topic == "/orbvi/depth/left/image" ||
      topic == "/orbvi/depth/panorama") {
    return StreamDemand::Depth;
  }
  return std::nullopt;
}

void StreamDemandTracker::RegisterChannel(
    std::uint64_t channel_id,
    std::string topic) {
  std::lock_guard<std::mutex> lock(mutex_);
  auto& channel = channels_[channel_id];
  if (channel.subscriber_client_ids.empty()) {
    channel.topic = std::move(topic);
    channel.stream = StreamDemandForTopic(channel.topic);
  }
}

void StreamDemandTracker::Subscribe(
    std::uint64_t channel_id,
    std::uint32_t client_id) {
  std::lock_guard<std::mutex> lock(mutex_);
  const auto channel = channels_.find(channel_id);
  if (channel == channels_.end()) {
    return;
  }
  if (!channel->second.subscriber_client_ids.insert(client_id).second) {
    return;
  }
  ++topic_subscriber_counts_[channel->second.topic];
  if (channel->second.stream.has_value()) {
    ++subscriber_counts_[ToIndex(*channel->second.stream)];
  }
}

void StreamDemandTracker::Unsubscribe(
    std::uint64_t channel_id,
    std::uint32_t client_id) {
  std::lock_guard<std::mutex> lock(mutex_);
  const auto channel = channels_.find(channel_id);
  if (channel == channels_.end() ||
      channel->second.subscriber_client_ids.erase(client_id) == 0) {
    return;
  }
  auto& topic_count =
      topic_subscriber_counts_[channel->second.topic];
  if (topic_count > 0) {
    --topic_count;
  }
  if (channel->second.stream.has_value()) {
    auto& stream_count =
        subscriber_counts_[ToIndex(*channel->second.stream)];
    if (stream_count > 0) {
      --stream_count;
    }
  }
}

void StreamDemandTracker::ClearSubscriptions() {
  std::lock_guard<std::mutex> lock(mutex_);
  for (auto& entry : channels_) {
    entry.second.subscriber_client_ids.clear();
  }
  topic_subscriber_counts_.clear();
  subscriber_counts_.fill(0);
}

bool StreamDemandTracker::IsRequested(StreamDemand stream) const {
  return SubscriberCount(stream) > 0;
}

bool StreamDemandTracker::IsTopicRequested(
    const std::string& topic) const {
  std::lock_guard<std::mutex> lock(mutex_);
  const auto count = topic_subscriber_counts_.find(topic);
  return count != topic_subscriber_counts_.end() && count->second > 0;
}

std::size_t StreamDemandTracker::SubscriberCount(StreamDemand stream) const {
  std::lock_guard<std::mutex> lock(mutex_);
  return subscriber_counts_[ToIndex(stream)];
}

}  // namespace orbvi_studio
