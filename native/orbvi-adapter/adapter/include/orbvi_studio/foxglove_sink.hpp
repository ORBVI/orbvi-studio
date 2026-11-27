#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "orbvi_studio/bridge_health.hpp"
#include "orbvi_studio/device_connection.hpp"
#include "orbvi_studio/ports.hpp"
#include "orbvi_studio/recording.hpp"
#include "orbvi_studio/stream_demand.hpp"

namespace orbvi_studio {

struct FoxgloveServerConfig {
  std::string host = "127.0.0.1";
  std::uint16_t port = 8765;
  std::string name = "ORBVI STUDIO";
  std::uint32_t image_pacing_latency_ms = 0;
  std::size_t image_pacing_max_queue_depth = 8;
};

struct ImagePacingStatus {
  bool enabled = false;
  bool transport_tcp_nodelay = false;
  std::uint32_t latency_ms = 0;
  std::size_t max_queue_depth = 0;
  std::uint64_t startup_discarded = 0;
  std::uint64_t dropped = 0;
  std::uint64_t rejected = 0;
  std::uint64_t publish_failures = 0;
  struct Topic {
    std::string name;
    std::uint64_t startup_discarded = 0;
    std::uint64_t dropped = 0;
    std::uint64_t rejected = 0;
  };
  std::vector<Topic> topics;
};

class FoxgloveSdkSink final : public FoxgloveSink {
 public:
  static std::unique_ptr<FoxgloveSdkSink> Create(
      FoxgloveServerConfig config,
      std::string* error);

  ~FoxgloveSdkSink() override;
  FoxgloveSdkSink(const FoxgloveSdkSink&) = delete;
  FoxgloveSdkSink& operator=(const FoxgloveSdkSink&) = delete;

  PublishResult Advertise(const EncodedMessage& definition);
  PublishResult Publish(const EncodedMessage& message) override;
  PublishResult PublishImage(const CompressedImageFrame& image);
  PublishResult PublishPointCloud(const PointCloudFrame& point_cloud);
  PublishResult PublishPose(const PoseFrame& pose);
  PublishResult PublishRawImage(const RawImageFrame& image);
  PublishResult PublishConnectionStatus(
      const DeviceConnectionStatus& status);
  PublishResult PublishBridgeHealth(const BridgeHealth& health);
  PublishResult PublishRecordingStatus(const RecordingStatus& status);
  std::optional<RecordingCommandResult> TakeRecordingCommand();
  std::optional<DeviceConnectionCommandResult>
  TakeDeviceConnectionCommand();
  bool stream_requested(StreamDemand stream) const;
  bool topic_requested(const std::string& topic) const;
  std::uint32_t connected_client_count() const;
  std::uint16_t port() const;
  ImagePacingStatus image_pacing_status() const;

 private:
  class Impl;
  explicit FoxgloveSdkSink(std::unique_ptr<Impl> impl);

  std::unique_ptr<Impl> impl_;
};

}  // namespace orbvi_studio
