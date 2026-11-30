#include "orbvi_studio/foxglove_sink.hpp"

#include <atomic>
#include <array>
#include <chrono>
#include <cstddef>
#include <cstring>
#include <memory>
#include <mutex>
#include <optional>
#include <string_view>
#include <unordered_map>
#include <utility>

#include <foxglove/channel.hpp>
#include <foxglove/error.hpp>
#include <foxglove/messages.hpp>
#include <foxglove/schema.hpp>
#include <foxglove/websocket.hpp>

#include "orbvi_studio/client_presence.hpp"
#include "orbvi_studio/message_mapper.hpp"
#include "orbvi_studio/timestamp_pacer.hpp"

namespace orbvi_studio {

#ifndef ORBVI_STUDIO_TRANSPORT_TCP_NODELAY
#define ORBVI_STUDIO_TRANSPORT_TCP_NODELAY 0
#endif

namespace {

TimestampPacerConfig WithImagePacingPhase(
    TimestampPacerConfig config,
    std::uint64_t phase_us) {
  if (config.latency > std::chrono::milliseconds::zero()) {
    config.phase = std::chrono::microseconds(phase_us);
  }
  return config;
}

// A 20 Hz image group has a 50 ms source period. Large raw/panorama/BEV payloads
// get 8 ms lanes; the smaller rectified ROI JPEGs use the gaps between them.
// This keeps all source frames while avoiding a four-large-JPEG burst at the
// Foxglove SDK's shared async writer.
constexpr std::array<std::uint64_t, 22> kCompressedImagePhaseUs{{
    0, 8'000, 16'000, 24'000,
    0, 8'000, 16'000, 24'000,
    0, 8'000, 16'000, 24'000,
    2'000, 4'000, 10'000, 12'000,
    18'000, 20'000, 26'000, 28'000,
    32'000, 40'000,
}};

constexpr std::array<std::uint64_t, 3> kRawImagePhaseUs{{
    0,
    0,
    8'000,
}};

}  // namespace

class FoxgloveSdkSink::Impl {
 public:
  struct DynamicRawChannel {
    std::string schema_name;
    std::string schema_data;
    std::unique_ptr<foxglove::RawChannel> channel;
  };

  template <typename Channel, typename Message>
  struct ImageChannelState {
    struct PendingMessage {
      Message message;
      std::uint64_t timestamp_ns = 0;
    };

    ImageChannelState(
        Channel value,
        const TimestampPacerConfig& pacing_config,
        std::atomic_uint64_t* async_publish_failures)
        : channel(std::move(value)),
          async_publish_failures(async_publish_failures) {
      if (pacing_config.latency > std::chrono::milliseconds::zero()) {
        pacer = std::make_unique<TimestampPacer<PendingMessage>>(
            pacing_config,
            [this](PendingMessage&& pending) {
              std::lock_guard<std::mutex> lock(publish_mutex);
              const auto result =
                  channel.log(pending.message, pending.timestamp_ns);
              if (result != foxglove::FoxgloveError::Ok) {
                this->async_publish_failures->fetch_add(
                    1, std::memory_order_relaxed);
              }
            });
      }
    }

    PublishResult PublishMessage(Message message, std::uint64_t timestamp_ns) {
      if (pacer) {
        if (!pacer->Enqueue(
                timestamp_ns,
                PendingMessage{std::move(message), timestamp_ns})) {
          return PublishResult::Failure(
              "image pacing rejected a non-monotonic timestamp");
        }
        return PublishResult::Success();
      }

      std::lock_guard<std::mutex> lock(publish_mutex);
      const auto result = channel.log(message, timestamp_ns);
      if (result != foxglove::FoxgloveError::Ok) {
        return PublishResult::Failure(foxglove::strerror(result));
      }
      return PublishResult::Success();
    }

    TimestampPacerStats pacing_stats() const {
      return pacer ? pacer->stats() : TimestampPacerStats{};
    }

    Channel channel;
    std::mutex publish_mutex;
    std::atomic_uint64_t* async_publish_failures;
    std::unique_ptr<TimestampPacer<PendingMessage>> pacer;
  };

  using CompressedImageChannelState = ImageChannelState<
      foxglove::messages::CompressedImageChannel,
      foxglove::messages::CompressedImage>;
  using RawImageChannelState = ImageChannelState<
      foxglove::messages::RawImageChannel,
      foxglove::messages::RawImage>;

  std::string schema;
  std::string connection_status_schema;
  std::string bridge_health_schema;
  std::string recording_status_schema;
  std::shared_ptr<ClientPresence> client_presence;
  std::shared_ptr<DeviceConnectionCommandInbox> command_inbox;
  std::shared_ptr<RecordingCommandInbox> recording_inbox;
  std::shared_ptr<StreamDemandTracker> stream_demand;
  std::optional<foxglove::WebSocketServer> server;
  std::optional<foxglove::RawChannel> status_channel;
  std::optional<foxglove::RawChannel> connection_status_channel;
  std::optional<foxglove::RawChannel> bridge_health_channel;
  std::optional<foxglove::RawChannel> recording_status_channel;
  std::mutex data_channels_mutex;
  std::unordered_map<std::string, DynamicRawChannel> data_channels;
  std::mutex point_cloud_channel_mutex;
  std::unordered_map<std::string,
      std::unique_ptr<foxglove::messages::PointCloudChannel>> point_cloud_channels;
  std::mutex pose_channels_mutex;
  std::unordered_map<
      std::string,
      std::unique_ptr<foxglove::messages::PoseInFrameChannel>>
      pose_channels;
  TimestampPacerConfig image_pacing_config;
  std::uint32_t image_pacing_latency_ms = 0;
  std::size_t image_pacing_max_queue_depth = 8;
  std::atomic_uint64_t async_image_publish_failures{0};
  std::mutex raw_image_channels_mutex;
  std::unordered_map<
      std::string,
      std::shared_ptr<RawImageChannelState>>
      raw_image_channels;
  std::mutex image_channels_mutex;
  std::unordered_map<
      std::string,
      std::shared_ptr<CompressedImageChannelState>>
      image_channels;
};

std::unique_ptr<FoxgloveSdkSink> FoxgloveSdkSink::Create(
    FoxgloveServerConfig config,
    std::string* error) {
  auto impl = std::make_unique<Impl>();
  impl->client_presence = std::make_shared<ClientPresence>();
  impl->command_inbox = std::make_shared<DeviceConnectionCommandInbox>();
  impl->recording_inbox = std::make_shared<RecordingCommandInbox>();
  impl->stream_demand = std::make_shared<StreamDemandTracker>();
  if (config.image_pacing_latency_ms > 0 &&
      config.image_pacing_max_queue_depth == 0) {
    if (error != nullptr) {
      *error = "image pacing queue depth must be greater than zero";
    }
    return nullptr;
  }
  if (config.image_pacing_latency_ms > 0 &&
      ORBVI_STUDIO_TRANSPORT_TCP_NODELAY == 0) {
    if (error != nullptr) {
      *error =
          "image pacing requires TCP_NODELAY-patched Foxglove SDK";
    }
    return nullptr;
  }
  impl->image_pacing_latency_ms = config.image_pacing_latency_ms;
  impl->image_pacing_max_queue_depth =
      config.image_pacing_max_queue_depth;
  impl->image_pacing_config = {
      std::chrono::milliseconds(config.image_pacing_latency_ms),
      config.image_pacing_max_queue_depth,
  };

  foxglove::WebSocketServerOptions options;
  options.host = std::move(config.host);
  options.port = config.port;
  options.name = std::move(config.name);
  options.capabilities =
      foxglove::WebSocketServerCapabilities::ClientPublish;
  options.supported_encodings = {"json"};
  const auto command_inbox = impl->command_inbox;
  const auto recording_inbox = impl->recording_inbox;
  const auto client_presence = impl->client_presence;
  const auto stream_demand = impl->stream_demand;
  const auto subscription_lifecycle_mutex =
      std::make_shared<std::mutex>();
  options.callbacks.onClientConnect =
      [client_presence, subscription_lifecycle_mutex]() {
        std::lock_guard<std::mutex> lock(*subscription_lifecycle_mutex);
        client_presence->Connected();
      };
  options.callbacks.onClientDisconnect =
      [client_presence, stream_demand, subscription_lifecycle_mutex]() {
        std::lock_guard<std::mutex> lock(*subscription_lifecycle_mutex);
        client_presence->Disconnected();
        if (client_presence->Count() == 0) {
          stream_demand->ClearSubscriptions();
        }
      };
  options.callbacks.onSubscribe =
      [stream_demand, subscription_lifecycle_mutex](
          std::uint64_t channel_id,
          const foxglove::ClientMetadata& client) {
        std::lock_guard<std::mutex> lock(
            *subscription_lifecycle_mutex);
        stream_demand->Subscribe(channel_id, client.id);
      };
  options.callbacks.onUnsubscribe =
      [stream_demand, subscription_lifecycle_mutex](
          std::uint64_t channel_id,
          const foxglove::ClientMetadata& client) {
        std::lock_guard<std::mutex> lock(
            *subscription_lifecycle_mutex);
        stream_demand->Unsubscribe(channel_id, client.id);
      };
  options.callbacks.onClientAdvertise =
      [command_inbox, recording_inbox](
          std::uint32_t client_id,
          const foxglove::ClientChannel& channel) {
        command_inbox->RegisterChannel(
            client_id,
            channel.id,
            channel.topic,
            channel.schema_name,
            channel.encoding);
        recording_inbox->RegisterChannel(client_id, channel.id, channel.topic,
                                        channel.schema_name, channel.encoding);
      };
  options.callbacks.onMessageData =
      [command_inbox, recording_inbox](
          std::uint32_t client_id,
          std::uint32_t channel_id,
          const std::byte* data,
          std::size_t data_len) {
        command_inbox->ReceiveMessage(
            client_id,
            channel_id,
            std::string_view(
                reinterpret_cast<const char*>(data),
                data_len));
        recording_inbox->ReceiveMessage(client_id, channel_id,
            std::string_view(reinterpret_cast<const char*>(data), data_len));
      };
  options.callbacks.onClientUnadvertise =
      [command_inbox, recording_inbox](
          std::uint32_t client_id,
          std::uint32_t channel_id) {
        command_inbox->UnregisterChannel(client_id, channel_id);
        recording_inbox->UnregisterChannel(client_id, channel_id);
      };
  auto server_result = foxglove::WebSocketServer::create(std::move(options));
  if (!server_result.has_value()) {
    if (error != nullptr) {
      *error = foxglove::strerror(server_result.error());
    }
    return nullptr;
  }
  impl->server.emplace(std::move(server_result.value()));

  const auto status_definition = EncodeDeviceStatus(DeviceSnapshot{});
  impl->schema = status_definition.schema;
  const foxglove::Schema schema{
      status_definition.schema_name,
      "jsonschema",
      reinterpret_cast<const std::byte*>(impl->schema.data()),
      impl->schema.size(),
  };
  auto channel_result =
      foxglove::RawChannel::create(status_definition.topic, "json", schema);
  if (!channel_result.has_value()) {
    if (error != nullptr) {
      *error = foxglove::strerror(channel_result.error());
    }
    return nullptr;
  }
  impl->status_channel.emplace(std::move(channel_result.value()));
  impl->stream_demand->RegisterChannel(
      impl->status_channel->id(), status_definition.topic);

  const auto connection_definition =
      EncodeDeviceConnectionStatus(DeviceConnectionStatus{});
  impl->connection_status_schema = connection_definition.schema;
  const foxglove::Schema connection_schema{
      connection_definition.schema_name,
      "jsonschema",
      reinterpret_cast<const std::byte*>(
          impl->connection_status_schema.data()),
      impl->connection_status_schema.size(),
  };
  auto connection_channel_result = foxglove::RawChannel::create(
      connection_definition.topic,
      "json",
      connection_schema);
  if (!connection_channel_result.has_value()) {
    if (error != nullptr) {
      *error = foxglove::strerror(connection_channel_result.error());
    }
    return nullptr;
  }
  impl->connection_status_channel.emplace(
      std::move(connection_channel_result.value()));
  impl->stream_demand->RegisterChannel(
      impl->connection_status_channel->id(),
      connection_definition.topic);

  const auto health_definition = EncodeBridgeHealth(BridgeHealth{});
  impl->bridge_health_schema = health_definition.schema;
  const foxglove::Schema health_schema{
      health_definition.schema_name,
      "jsonschema",
      reinterpret_cast<const std::byte*>(
          impl->bridge_health_schema.data()),
      impl->bridge_health_schema.size(),
  };
  auto health_channel_result = foxglove::RawChannel::create(
      health_definition.topic,
      "json",
      health_schema);
  if (!health_channel_result.has_value()) {
    if (error != nullptr) {
      *error = foxglove::strerror(health_channel_result.error());
    }
    return nullptr;
  }
  impl->bridge_health_channel.emplace(
      std::move(health_channel_result.value()));
  impl->stream_demand->RegisterChannel(
      impl->bridge_health_channel->id(),
      health_definition.topic);

  const auto recording_definition = EncodeRecordingStatus(RecordingStatus{});
  impl->recording_status_schema = recording_definition.schema;
  const foxglove::Schema recording_schema{
      recording_definition.schema_name, "jsonschema",
      reinterpret_cast<const std::byte*>(impl->recording_status_schema.data()),
      impl->recording_status_schema.size()};
  auto recording_channel = foxglove::RawChannel::create(
      recording_definition.topic, "json", recording_schema);
  if (!recording_channel.has_value()) {
    if (error != nullptr) *error = foxglove::strerror(recording_channel.error());
    return nullptr;
  }
  impl->recording_status_channel.emplace(std::move(recording_channel.value()));
  impl->stream_demand->RegisterChannel(impl->recording_status_channel->id(),
                                       recording_definition.topic);

  const auto create_compressed_image_channel =
      [&impl, error](
          const std::string& topic,
          const TimestampPacerConfig& pacing_config) {
        auto result =
            foxglove::messages::CompressedImageChannel::create(topic);
        if (!result.has_value()) {
          if (error != nullptr) {
            *error = foxglove::strerror(result.error());
          }
          return false;
        }
        auto channel = std::make_shared<Impl::CompressedImageChannelState>(
            std::move(result.value()),
            pacing_config,
            &impl->async_image_publish_failures);
        impl->stream_demand->RegisterChannel(channel->channel.id(), topic);
        impl->image_channels.emplace(topic, std::move(channel));
        return true;
      };

  const std::array<const char*, 22> compressed_image_topics{{
      "/orbvi/raw/camera_0/image/compressed",
      "/orbvi/raw/camera_1/image/compressed",
      "/orbvi/raw/camera_2/image/compressed",
      "/orbvi/raw/camera_3/image/compressed",
      "/orbvi/raw/front/image/compressed",
      "/orbvi/raw/right/image/compressed",
      "/orbvi/raw/rear/image/compressed",
      "/orbvi/raw/left/image/compressed",
      "/orbvi/raw/port_0/image/compressed",
      "/orbvi/raw/port_1/image/compressed",
      "/orbvi/raw/port_2/image/compressed",
      "/orbvi/raw/port_3/image/compressed",
      "/orbvi/rectified/front/left/image/compressed",
      "/orbvi/rectified/front/right/image/compressed",
      "/orbvi/rectified/right/left/image/compressed",
      "/orbvi/rectified/right/right/image/compressed",
      "/orbvi/rectified/rear/left/image/compressed",
      "/orbvi/rectified/rear/right/image/compressed",
      "/orbvi/rectified/left/left/image/compressed",
      "/orbvi/rectified/left/right/image/compressed",
      "/orbvi/panorama/image/compressed",
      "/orbvi/bev/image/compressed",
  }};
  static_assert(compressed_image_topics.size() == kCompressedImagePhaseUs.size(),
                "every compressed image topic needs a pacing phase");
  for (std::size_t index = 0;
       index < compressed_image_topics.size();
       ++index) {
    if (!create_compressed_image_channel(
            compressed_image_topics[index],
            WithImagePacingPhase(
                impl->image_pacing_config,
                kCompressedImagePhaseUs[index]))) {
      return nullptr;
    }
  }

  for (const auto* topic : {"/orbvi/lidar/points", "/orbvi/depth/points",
                            "/orbvi/lidar/registered/points"}) {
    auto result = foxglove::messages::PointCloudChannel::create(topic);
    if (!result.has_value()) {
      if (error != nullptr) {
        *error = foxglove::strerror(result.error());
      }
      return nullptr;
    }
    auto channel = std::make_unique<foxglove::messages::PointCloudChannel>(
        std::move(result.value()));
    impl->stream_demand->RegisterChannel(channel->id(), topic);
    impl->point_cloud_channels.emplace(topic, std::move(channel));
  }

  const std::array<const char*, 2> pose_topics{{
      "/orbvi/vio/propagated/pose",
      "/orbvi/vio/optimized/pose",
  }};
  for (const auto* topic : pose_topics) {
    auto result =
        foxglove::messages::PoseInFrameChannel::create(topic);
    if (!result.has_value()) {
      if (error != nullptr) {
        *error = foxglove::strerror(result.error());
      }
      return nullptr;
    }
    auto channel = std::make_unique<
        foxglove::messages::PoseInFrameChannel>(
        std::move(result.value()));
    impl->stream_demand->RegisterChannel(channel->id(), topic);
    impl->pose_channels.emplace(topic, std::move(channel));
  }

  const std::array<const char*, 11> raw_image_topics{{
      "/orbvi/disparity/image",
      "/orbvi/depth/image",
      "/orbvi/depth/panorama",
      "/orbvi/disparity/front/image",
      "/orbvi/disparity/right/image",
      "/orbvi/disparity/rear/image",
      "/orbvi/disparity/left/image",
      "/orbvi/depth/front/image",
      "/orbvi/depth/right/image",
      "/orbvi/depth/rear/image",
      "/orbvi/depth/left/image",
  }};
  for (std::size_t index = 0; index < raw_image_topics.size(); ++index) {
    const auto* topic = raw_image_topics[index];
    auto result = foxglove::messages::RawImageChannel::create(topic);
    if (!result.has_value()) {
      if (error != nullptr) {
        *error = foxglove::strerror(result.error());
      }
      return nullptr;
    }
    auto channel = std::make_shared<Impl::RawImageChannelState>(
        std::move(result.value()),
        WithImagePacingPhase(
            impl->image_pacing_config,
            kRawImagePhaseUs[index % kRawImagePhaseUs.size()]),
        &impl->async_image_publish_failures);
    impl->stream_demand->RegisterChannel(channel->channel.id(), topic);
    impl->raw_image_channels.emplace(topic, std::move(channel));
  }
  return std::unique_ptr<FoxgloveSdkSink>(
      new FoxgloveSdkSink(std::move(impl)));
}

FoxgloveSdkSink::FoxgloveSdkSink(std::unique_ptr<Impl> impl)
    : impl_(std::move(impl)) {}

FoxgloveSdkSink::~FoxgloveSdkSink() = default;

PublishResult FoxgloveSdkSink::Advertise(
    const EncodedMessage& definition) {
  if (definition.topic.empty() || definition.schema_name.empty() ||
      definition.schema.empty()) {
    return PublishResult::Failure(
        "topic, schema name, and schema must not be empty");
  }

  std::lock_guard<std::mutex> lock(impl_->data_channels_mutex);
  auto iterator = impl_->data_channels.find(definition.topic);
  if (iterator != impl_->data_channels.end()) {
    if (iterator->second.schema_name != definition.schema_name ||
        iterator->second.schema_data != definition.schema) {
      return PublishResult::Failure(
          "channel schema changed for " + definition.topic);
    }
    return PublishResult::Success();
  }

  auto inserted = impl_->data_channels.emplace(
      definition.topic,
      Impl::DynamicRawChannel{
          definition.schema_name,
          definition.schema,
          nullptr,
      });
  iterator = inserted.first;
  const foxglove::Schema schema{
      iterator->second.schema_name,
      "jsonschema",
      reinterpret_cast<const std::byte*>(
          iterator->second.schema_data.data()),
      iterator->second.schema_data.size(),
  };
  auto channel_result =
      foxglove::RawChannel::create(definition.topic, "json", schema);
  if (!channel_result.has_value()) {
    const auto error =
        std::string(foxglove::strerror(channel_result.error()));
    impl_->data_channels.erase(iterator);
    return PublishResult::Failure(error);
  }
  iterator->second.channel = std::make_unique<foxglove::RawChannel>(
      std::move(channel_result.value()));
  impl_->stream_demand->RegisterChannel(
      iterator->second.channel->id(), definition.topic);
  return PublishResult::Success();
}

PublishResult FoxgloveSdkSink::Publish(const EncodedMessage& message) {
  if (message.topic == "/orbvi/device/status" &&
      message.schema_name == "orbvi.DeviceStatus") {
    if (!impl_->status_channel.has_value()) {
      return PublishResult::Failure("status channel is not available");
    }

    const auto result = impl_->status_channel->log(
        reinterpret_cast<const std::byte*>(message.payload.data()),
        message.payload.size(),
        message.timestamp_ns);
    if (result != foxglove::FoxgloveError::Ok) {
      return PublishResult::Failure(foxglove::strerror(result));
    }
    return PublishResult::Success();
  }

  if (message.topic.empty() || message.schema_name.empty() ||
      message.schema.empty() || message.payload.empty()) {
    return PublishResult::Failure(
        "topic, schema name, schema, and payload must not be empty");
  }

  std::lock_guard<std::mutex> lock(impl_->data_channels_mutex);
  auto iterator = impl_->data_channels.find(message.topic);
  if (iterator == impl_->data_channels.end()) {
    auto inserted = impl_->data_channels.emplace(
        message.topic,
        Impl::DynamicRawChannel{
            message.schema_name,
            message.schema,
            nullptr,
        });
    iterator = inserted.first;
    const foxglove::Schema schema{
        iterator->second.schema_name,
        "jsonschema",
        reinterpret_cast<const std::byte*>(
            iterator->second.schema_data.data()),
        iterator->second.schema_data.size(),
    };
    auto channel_result =
        foxglove::RawChannel::create(message.topic, "json", schema);
    if (!channel_result.has_value()) {
      const auto error = std::string(foxglove::strerror(channel_result.error()));
      impl_->data_channels.erase(iterator);
      return PublishResult::Failure(error);
    }
    iterator->second.channel = std::make_unique<foxglove::RawChannel>(
        std::move(channel_result.value()));
    impl_->stream_demand->RegisterChannel(
        iterator->second.channel->id(), message.topic);
  } else if (iterator->second.schema_name != message.schema_name ||
             iterator->second.schema_data != message.schema) {
    return PublishResult::Failure(
        "channel schema changed for " + message.topic);
  }

  const auto result = iterator->second.channel->log(
      reinterpret_cast<const std::byte*>(message.payload.data()),
      message.payload.size(),
      message.timestamp_ns);
  if (result != foxglove::FoxgloveError::Ok) {
    return PublishResult::Failure(foxglove::strerror(result));
  }
  return PublishResult::Success();
}

PublishResult FoxgloveSdkSink::PublishImage(
    const CompressedImageFrame& image) {
  const auto* payload_data = image.payload_data();
  const auto payload_size = image.payload_size();
  if (image.topic.empty() || image.timestamp_ns == 0 ||
      payload_data == nullptr || payload_size == 0) {
    return PublishResult::Failure(
        "image topic, timestamp, and data must not be empty");
  }

  std::shared_ptr<Impl::CompressedImageChannelState> channel;
  {
    std::lock_guard<std::mutex> lock(impl_->image_channels_mutex);
    auto iterator = impl_->image_channels.find(image.topic);
    if (iterator == impl_->image_channels.end()) {
      auto channel_result =
          foxglove::messages::CompressedImageChannel::create(image.topic);
      if (!channel_result.has_value()) {
        return PublishResult::Failure(
            foxglove::strerror(channel_result.error()));
      }
      channel = std::make_shared<Impl::CompressedImageChannelState>(
          std::move(channel_result.value()),
          impl_->image_pacing_config,
          &impl_->async_image_publish_failures);
      impl_->stream_demand->RegisterChannel(
          channel->channel.id(), image.topic);
      impl_->image_channels.emplace(image.topic, channel);
    } else {
      channel = iterator->second;
    }
  }

  foxglove::messages::CompressedImage message;
  message.timestamp = foxglove::messages::Timestamp{
      static_cast<std::uint32_t>(image.timestamp_ns / 1'000'000'000ULL),
      static_cast<std::uint32_t>(image.timestamp_ns % 1'000'000'000ULL),
  };
  message.frame_id = image.frame_id;
  message.format = image.format;
  message.data.resize(payload_size);
  std::memcpy(message.data.data(), payload_data, payload_size);

  return channel->PublishMessage(std::move(message), image.timestamp_ns);
}

PublishResult FoxgloveSdkSink::PublishPointCloud(
    const PointCloudFrame& point_cloud) {
  if (point_cloud.topic.empty() || point_cloud.points.empty()) {
    return PublishResult::Failure(
        "point cloud topic and points must not be empty");
  }

  std::lock_guard<std::mutex> lock(impl_->point_cloud_channel_mutex);
  auto& channel = impl_->point_cloud_channels[point_cloud.topic];
  if (!channel) {
    auto channel_result =
        foxglove::messages::PointCloudChannel::create(point_cloud.topic);
    if (!channel_result.has_value()) {
      return PublishResult::Failure(
          foxglove::strerror(channel_result.error()));
    }
    channel = std::make_unique<foxglove::messages::PointCloudChannel>(
        std::move(channel_result.value()));
    impl_->stream_demand->RegisterChannel(channel->id(), point_cloud.topic);
  }

  using NumericType =
      foxglove::messages::PackedElementField::NumericType;
  const std::size_t point_stride = point_cloud.has_rgb && !point_cloud.has_intensity ? 15 : 20;
  foxglove::messages::PointCloud message;
  message.timestamp = foxglove::messages::Timestamp{
      static_cast<std::uint32_t>(
          point_cloud.timestamp_ns / 1'000'000'000ULL),
      static_cast<std::uint32_t>(
          point_cloud.timestamp_ns % 1'000'000'000ULL),
  };
  message.frame_id = point_cloud.frame_id;
  message.point_stride = static_cast<std::uint32_t>(point_stride);
  message.fields = {
      {"x", 0, NumericType::FLOAT32},
      {"y", 4, NumericType::FLOAT32},
      {"z", 8, NumericType::FLOAT32},
  };
  if (point_cloud.has_rgb) {
    message.fields.insert(message.fields.end(), {
        {"red", 12, NumericType::UINT8},
        {"green", 13, NumericType::UINT8},
        {"blue", 14, NumericType::UINT8},
    });
    if (point_cloud.has_intensity) {
      message.fields.push_back({"intensity", 16, NumericType::FLOAT32});
    }
  } else {
    message.fields.insert(message.fields.end(), {
        {"reflectivity", 12, NumericType::UINT8},
        {"tag", 13, NumericType::UINT8},
        {"line", 14, NumericType::UINT8},
        {"lidar_id", 15, NumericType::UINT8},
        {"offset_time", 16, NumericType::UINT32},
    });
  }
  message.data.resize(point_cloud.points.size() * point_stride);
  for (std::size_t index = 0; index < point_cloud.points.size(); ++index) {
    const auto& point = point_cloud.points[index];
    auto* target = message.data.data() + index * point_stride;
    std::memcpy(target + 0, &point.x, sizeof(point.x));
    std::memcpy(target + 4, &point.y, sizeof(point.y));
    std::memcpy(target + 8, &point.z, sizeof(point.z));
    if (point_cloud.has_rgb) {
      std::memcpy(target + 12, &point.r, sizeof(point.r));
      std::memcpy(target + 13, &point.g, sizeof(point.g));
      std::memcpy(target + 14, &point.b, sizeof(point.b));
      if (point_cloud.has_intensity) {
        std::memcpy(target + 16, &point.intensity, sizeof(point.intensity));
      }
    } else {
      std::memcpy(target + 12, &point.reflectivity, sizeof(point.reflectivity));
      std::memcpy(target + 13, &point.tag, sizeof(point.tag));
      std::memcpy(target + 14, &point.line, sizeof(point.line));
      std::memcpy(target + 15, &point_cloud.lidar_id, sizeof(point_cloud.lidar_id));
      std::memcpy(target + 16, &point.offset_time, sizeof(point.offset_time));
    }
  }

  const auto result = channel->log(message, point_cloud.timestamp_ns);
  if (result != foxglove::FoxgloveError::Ok) {
    return PublishResult::Failure(foxglove::strerror(result));
  }
  return PublishResult::Success();
}

PublishResult FoxgloveSdkSink::PublishPose(const PoseFrame& pose) {
  if (pose.topic.empty() || pose.frame_id.empty()) {
    return PublishResult::Failure(
        "pose topic and frame id must not be empty");
  }

  std::lock_guard<std::mutex> lock(impl_->pose_channels_mutex);
  auto iterator = impl_->pose_channels.find(pose.topic);
  if (iterator == impl_->pose_channels.end()) {
    auto channel_result =
        foxglove::messages::PoseInFrameChannel::create(pose.topic);
    if (!channel_result.has_value()) {
      return PublishResult::Failure(
          foxglove::strerror(channel_result.error()));
    }
    iterator = impl_->pose_channels
                   .emplace(
                       pose.topic,
                       std::make_unique<
                           foxglove::messages::PoseInFrameChannel>(
                           std::move(channel_result.value())))
                   .first;
    impl_->stream_demand->RegisterChannel(
        iterator->second->id(), pose.topic);
  }

  foxglove::messages::PoseInFrame message;
  message.timestamp = foxglove::messages::Timestamp{
      static_cast<std::uint32_t>(pose.timestamp_ns / 1'000'000'000ULL),
      static_cast<std::uint32_t>(pose.timestamp_ns % 1'000'000'000ULL),
  };
  message.frame_id = pose.frame_id;
  foxglove::messages::Pose foxglove_pose;
  foxglove_pose.position = foxglove::messages::Vector3{
      pose.position_x,
      pose.position_y,
      pose.position_z,
  };
  foxglove_pose.orientation = foxglove::messages::Quaternion{
      pose.orientation_x,
      pose.orientation_y,
      pose.orientation_z,
      pose.orientation_w,
  };
  message.pose = std::move(foxglove_pose);

  const auto result = iterator->second->log(message, pose.timestamp_ns);
  if (result != foxglove::FoxgloveError::Ok) {
    return PublishResult::Failure(foxglove::strerror(result));
  }
  return PublishResult::Success();
}

PublishResult FoxgloveSdkSink::PublishRawImage(
    const RawImageFrame& image) {
  if (image.topic.empty() || image.width == 0 || image.height == 0 ||
      image.step == 0 || image.encoding.empty() ||
      image.payload_data() == nullptr ||
      image.payload_size() == 0) {
    return PublishResult::Failure(
        "raw image topic, geometry, encoding, and data must be set");
  }

  std::shared_ptr<Impl::RawImageChannelState> channel;
  {
    std::lock_guard<std::mutex> lock(impl_->raw_image_channels_mutex);
    auto iterator = impl_->raw_image_channels.find(image.topic);
    if (iterator == impl_->raw_image_channels.end()) {
      auto channel_result =
          foxglove::messages::RawImageChannel::create(image.topic);
      if (!channel_result.has_value()) {
        return PublishResult::Failure(
            foxglove::strerror(channel_result.error()));
      }
      channel = std::make_shared<Impl::RawImageChannelState>(
          std::move(channel_result.value()),
          impl_->image_pacing_config,
          &impl_->async_image_publish_failures);
      impl_->stream_demand->RegisterChannel(
          channel->channel.id(), image.topic);
      impl_->raw_image_channels.emplace(image.topic, channel);
    } else {
      channel = iterator->second;
    }
  }

  foxglove::messages::RawImage message;
  message.timestamp = foxglove::messages::Timestamp{
      static_cast<std::uint32_t>(image.timestamp_ns / 1'000'000'000ULL),
      static_cast<std::uint32_t>(image.timestamp_ns % 1'000'000'000ULL),
  };
  message.frame_id = image.frame_id;
  message.width = image.width;
  message.height = image.height;
  message.step = image.step;
  message.encoding = image.encoding;
  message.data.resize(image.payload_size());
  std::memcpy(
      message.data.data(),
      image.payload_data(),
      image.payload_size());

  return channel->PublishMessage(std::move(message), image.timestamp_ns);
}

PublishResult FoxgloveSdkSink::PublishConnectionStatus(
    const DeviceConnectionStatus& status) {
  if (!impl_->connection_status_channel.has_value()) {
    return PublishResult::Failure(
        "connection status channel is not available");
  }
  const auto message = EncodeDeviceConnectionStatus(status);
  const auto result = impl_->connection_status_channel->log(
      reinterpret_cast<const std::byte*>(message.payload.data()),
      message.payload.size(),
      message.timestamp_ns);
  if (result != foxglove::FoxgloveError::Ok) {
    return PublishResult::Failure(foxglove::strerror(result));
  }
  return PublishResult::Success();
}

PublishResult FoxgloveSdkSink::PublishRecordingStatus(const RecordingStatus& status) {
  if (!impl_->recording_status_channel.has_value()) {
    return PublishResult::Failure("recording status channel is not available");
  }
  const auto message = EncodeRecordingStatus(status);
  const auto result = impl_->recording_status_channel->log(
      reinterpret_cast<const std::byte*>(message.payload.data()),
      message.payload.size(), message.timestamp_ns);
  if (result != foxglove::FoxgloveError::Ok)
    return PublishResult::Failure(foxglove::strerror(result));
  return PublishResult::Success();
}

PublishResult FoxgloveSdkSink::PublishBridgeHealth(
    const BridgeHealth& health) {
  if (!impl_->bridge_health_channel.has_value()) {
    return PublishResult::Failure(
        "bridge health channel is not available");
  }
  const auto message = EncodeBridgeHealth(health);
  const auto result = impl_->bridge_health_channel->log(
      reinterpret_cast<const std::byte*>(message.payload.data()),
      message.payload.size(),
      message.timestamp_ns);
  if (result != foxglove::FoxgloveError::Ok) {
    return PublishResult::Failure(foxglove::strerror(result));
  }
  return PublishResult::Success();
}

std::optional<DeviceConnectionCommandResult>
FoxgloveSdkSink::TakeDeviceConnectionCommand() {
  return impl_->command_inbox->TakeLatest();
}

std::optional<RecordingCommandResult> FoxgloveSdkSink::TakeRecordingCommand() {
  return impl_->recording_inbox->TakeLatest();
}

bool FoxgloveSdkSink::stream_requested(StreamDemand stream) const {
  return impl_->stream_demand->IsRequested(stream);
}

bool FoxgloveSdkSink::topic_requested(const std::string& topic) const {
  return impl_->stream_demand->IsTopicRequested(topic);
}

std::uint32_t FoxgloveSdkSink::connected_client_count() const {
  return impl_->client_presence->Count();
}

std::uint16_t FoxgloveSdkSink::port() const {
  return impl_->server.has_value() ? impl_->server->port() : 0;
}

ImagePacingStatus FoxgloveSdkSink::image_pacing_status() const {
  ImagePacingStatus status;
  status.enabled = impl_->image_pacing_latency_ms > 0;
  status.transport_tcp_nodelay =
      ORBVI_STUDIO_TRANSPORT_TCP_NODELAY != 0;
  status.latency_ms = impl_->image_pacing_latency_ms;
  status.max_queue_depth = impl_->image_pacing_max_queue_depth;
  {
    std::lock_guard<std::mutex> lock(impl_->image_channels_mutex);
    for (const auto& entry : impl_->image_channels) {
      const auto stats = entry.second->pacing_stats();
      status.startup_discarded += stats.startup_discarded;
      status.dropped += stats.dropped;
      status.rejected += stats.rejected;
      if (stats.startup_discarded != 0 || stats.dropped != 0 ||
          stats.rejected != 0) {
        status.topics.push_back({
            entry.first,
            stats.startup_discarded,
            stats.dropped,
            stats.rejected,
        });
      }
    }
  }
  {
    std::lock_guard<std::mutex> lock(impl_->raw_image_channels_mutex);
    for (const auto& entry : impl_->raw_image_channels) {
      const auto stats = entry.second->pacing_stats();
      status.startup_discarded += stats.startup_discarded;
      status.dropped += stats.dropped;
      status.rejected += stats.rejected;
      if (stats.startup_discarded != 0 || stats.dropped != 0 ||
          stats.rejected != 0) {
        status.topics.push_back({
            entry.first,
            stats.startup_discarded,
            stats.dropped,
            stats.rejected,
        });
      }
    }
  }
  status.publish_failures = impl_->async_image_publish_failures.load(
      std::memory_order_relaxed);
  return status;
}

}  // namespace orbvi_studio
