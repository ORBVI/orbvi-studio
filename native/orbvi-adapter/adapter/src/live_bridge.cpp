#include <atomic>
#include <chrono>
#include <cstdint>
#include <functional>
#include <iostream>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <thread>

#include "orbvi_studio/bridge_runtime.hpp"
#include "orbvi_studio/bridge_health.hpp"
#include "orbvi_studio/bridge_health_ticker.hpp"
#include "orbvi_studio/device_connection_lifecycle.hpp"
#include "orbvi_studio/endpoint_store.hpp"
#include "orbvi_studio/foxglove_sink.hpp"
#include "orbvi_studio/image_mapper.hpp"
#include "orbvi_studio/live_bridge.hpp"
#include "orbvi_studio/recording_session.hpp"
#include "orbvi_studio/orbvi_sdk_client_adapter.hpp"
#include "orbvi_studio/orbvi_sdk_source.hpp"
#include "orbvi_studio/sensor_mapper.hpp"
#include "orbvi_studio/stream_activation.hpp"
#include "orbvi_studio/user_facing_error.hpp"

namespace orbvi_studio {
namespace {

std::string EndpointLabel(const DeviceEndpoint& endpoint) {
  if (IsUsbTransport(endpoint.transport)) {
    return std::string(ToString(endpoint.transport)) + " USB " +
           std::to_string(endpoint.usb_vendor_id) + ":" +
           std::to_string(endpoint.usb_product_id) +
           " serial=" + endpoint.usb_serial;
  }
  return endpoint.host + ":" + std::to_string(endpoint.port);
}

bool AnyScalarTileRequested(
    const FoxgloveSdkSink* sink, const std::string& prefix) {
  for (const auto* direction : {"front", "right", "rear", "left"}) {
    if (sink->topic_requested(prefix + "/" + direction + "/image")) {
      return true;
    }
  }
  return false;
}

void PublishRequestedScalarTiles(
    FoxgloveSdkSink* sink, const RawImageFrame& image,
    const orbvi_sdk::MetadataMap* metadata) {
  if (!AnyScalarTileRequested(sink,
                             image.topic.substr(0, image.topic.rfind('/')))) {
    return;
  }
  auto tiles = SplitScalarImageTiles(image, metadata);
  if (!tiles.error.empty()) {
    std::cerr << "Scalar tile mapping warning: " << tiles.error << '\n';
    return;
  }
  for (const auto& tile : tiles.images) {
    if (sink->topic_requested(tile.topic)) {
      const auto published = sink->PublishRawImage(tile);
      if (!published.ok) {
        std::cerr << "Scalar tile publication warning: "
                  << published.error << '\n';
      }
    }
  }
}

std::uint64_t NowEpochNanoseconds() {
  const auto now = std::chrono::system_clock::now().time_since_epoch();
  return static_cast<std::uint64_t>(
      std::chrono::duration_cast<std::chrono::nanoseconds>(now).count());
}

bool IsLoopbackHost(const std::string& host) {
  return host == "127.0.0.1" || host == "localhost" || host == "::1";
}

struct DepthPanoramaCallbackResult {
  std::function<void(const orbvi_sdk::FrameView&)> callback;
  std::string error;
  orbvi_sdk::SdkErrorCode error_code = orbvi_sdk::SdkErrorCode::Ok;
};

std::string StreamDisplayName(orbvi_sdk::StreamId stream_id) {
  switch (stream_id) {
    case orbvi_sdk::StreamId::RawFisheye:
      return "原始鱼眼";
    case orbvi_sdk::StreamId::RectifiedFisheye:
      return "矫正图";
    case orbvi_sdk::StreamId::Imu:
      return "IMU";
    case orbvi_sdk::StreamId::LidarPointCloud:
      return "激光雷达点云";
    case orbvi_sdk::StreamId::RegisteredCloud:
      return "彩色稠密点云";
    case orbvi_sdk::StreamId::LidarImu:
      return "激光雷达 IMU";
    case orbvi_sdk::StreamId::Disparity:
      return "深度/视差";
    case orbvi_sdk::StreamId::PredictedPose:
      return "预测位姿";
    case orbvi_sdk::StreamId::OptimizedPose:
      return "优化位姿";
    case orbvi_sdk::StreamId::PanoDisplay:
      return "全景";
    case orbvi_sdk::StreamId::BevDisplay:
      return "BEV";
    default:
      return "数据流";
  }
}

struct StreamReconcileResult {
  std::string warning;
  std::string error_code;
  std::string log_error;
  bool reconnect_required = false;

  static StreamReconcileResult Ok() { return {}; }

  static StreamReconcileResult FromSdk(
      std::string stream_name,
      orbvi_sdk::SdkErrorCode code,
      std::string_view detail,
      std::string log_error) {
    StreamReconcileResult result;
    result.error_code = orbvi_sdk::ToString(code);
    result.warning = DescribeStreamWarning(
        stream_name, result.error_code, detail);
    result.log_error = std::move(log_error);
    result.reconnect_required = StreamStartRequiresReconnect(detail);
    return result;
  }
};

DepthPanoramaCallbackResult MakeDepthPanoramaCallback(
    OrbviSdkClientAdapter& client,
    FoxgloveSdkSink& sink,
    const std::shared_ptr<std::atomic_uint64_t>&
        stream_error_count) {
  const auto calibration_status = client.GetCalibration();
  if (!calibration_status.ok) {
    return {
        {},
        "depth panorama calibration: " + calibration_status.error,
        calibration_status.error_code};
  }
  auto calibration = orbvi_sdk::MakeDepthCalibration(
      calibration_status.value);
  if (!calibration.ok()) {
    return {
        {},
        "depth panorama calibration: " + calibration.error().message,
        calibration.error().code};
  }
  const orbvi_sdk::DepthPanoramaOptions options;
  auto lookup = orbvi_sdk::BuildDepthPanoramaLookup(
      calibration.value(), options);
  if (!lookup.ok()) {
    return {
        {},
        "depth panorama lookup: " + lookup.error().message,
        lookup.error().code};
  }

  auto shared_calibration =
      std::make_shared<const orbvi_sdk::DepthCalibration>(
          std::move(calibration.value()));
  auto shared_lookup =
      std::make_shared<const orbvi_sdk::DepthPanoramaLookup>(
          std::move(lookup.value()));
  return {
      [
          sink_pointer = &sink,
          stream_error_count,
          shared_calibration,
          shared_lookup,
          options](const orbvi_sdk::FrameView& frame) {
        if (!sink_pointer->topic_requested(
                "/orbvi/depth/panorama")) {
          return;
        }
        auto generated = orbvi_sdk::GenerateDepthPanorama(
            frame,
            *shared_calibration,
            *shared_lookup,
            options);
        if (!generated.ok()) {
          const auto count = ++(*stream_error_count);
          if (count == 1 || count % 100 == 0) {
            std::cerr
                << "Depth panorama generation warning ("
                << count << "): "
                << generated.error().message << '\n';
          }
          return;
        }
        const auto panorama =
            MapDepthPanorama(
                generated.value().view());
        if (!panorama.error.empty() ||
            !panorama.image.has_value()) {
          const auto count = ++(*stream_error_count);
          if (count == 1 || count % 100 == 0) {
            std::cerr
                << "Depth panorama mapping warning ("
                << count << "): "
                << panorama.error << '\n';
          }
          return;
        }
        const auto published =
            sink_pointer->PublishRawImage(*panorama.image);
        if (!published.ok) {
          const auto count = ++(*stream_error_count);
          if (count == 1 || count % 100 == 0) {
            std::cerr
                << "Depth panorama publication warning ("
                << count << "): "
                << published.error << '\n';
          }
        }
      },
      {},
  };
}

}  // namespace

LiveBridge::LiveBridge(LiveBridgeOptions options)
    : options_(std::move(options)) {}

int LiveBridge::Run(const std::function<bool()>& stop_requested) {
  auto options = options_;

  if (!options.device_endpoint_explicit && !options.endpoint_config.empty()) {
    const auto stored =
        orbvi_studio::LoadDeviceEndpoint(options.endpoint_config);
    if (stored.ok && stored.found) {
      options.device_endpoint = stored.endpoint;
      options.device_host = stored.host;
      options.device_port = stored.port;
      std::cout << "Restored ORBVI STUDIO device endpoint "
                << EndpointLabel(options.device_endpoint) << '\n';
    } else if (!stored.ok) {
      std::cerr << "Endpoint persistence warning: " << stored.error << '\n';
    }
  }

  if (options.device_endpoint.transport == DeviceTransport::Network) {
    options.device_endpoint.host = options.device_host;
    options.device_endpoint.port = options.device_port;
  }

  if (!options.allow_remote_foxglove_clients &&
      !IsLoopbackHost(options.foxglove_host)) {
    std::cerr
        << "Refusing non-loopback Foxglove bind "
        << options.foxglove_host
        << "; pass --allow-remote only on a trusted network\n";
    return 1;
  }

  std::string sink_error;
  auto sink = orbvi_studio::FoxgloveSdkSink::Create(
      {
          options.foxglove_host,
          options.foxglove_port,
          "ORBVI STUDIO",
          options.image_pacing_latency_ms,
          options.image_pacing_queue_depth,
      },
      &sink_error);
  if (sink == nullptr) {
    std::cerr << "Failed to start Foxglove WebSocket server: "
              << sink_error << '\n';
    return 1;
  }
  const orbvi_studio::EncodedMessage stream_definitions[] = {
      orbvi_studio::DescribeImuChannel(false),
      orbvi_studio::DescribeImuChannel(true),
      orbvi_studio::DescribeVioOdometryChannel("propagated"),
      orbvi_studio::DescribeVioOdometryChannel("optimized"),
  };
  for (const auto& definition : stream_definitions) {
    const auto advertised = sink->Advertise(definition);
    if (!advertised.ok) {
      std::cerr << "Failed to advertise " << definition.topic << ": "
                << advertised.error << '\n';
      return 1;
    }
  }

  const auto make_client =
      [&options](const DeviceEndpoint& endpoint) {
        OrbviSdkClientOptions client_options;
        client_options.endpoint = endpoint;
        client_options.host = endpoint.host;
        client_options.control_port = endpoint.port;
        client_options.connect_timeout_ms = options.connect_timeout_ms;
        client_options.read_timeout_ms = options.read_timeout_ms;
        return std::make_unique<
            OrbviSdkClientAdapter>(client_options);
      };

  auto client = make_client(options.device_endpoint);
  auto* stream_client = client.get();
  OrbviSdkSourceOptions source_options;
  source_options.transport = options.device_endpoint.transport;
  source_options.uvc_product = options.device_endpoint.uvc_product;
  source_options.usb_serial = options.device_endpoint.usb_serial;
  OrbviSdkSource source(std::move(client), source_options);
  BridgeRuntime runtime(source, *sink);

  std::cout << "ORBVI STUDIO listening on ws://" << options.foxglove_host
            << ':' << sink->port() << " and polling "
            << EndpointLabel(options.device_endpoint) << '\n';
  if (options.image_pacing_latency_ms > 0) {
    std::cout << "Foxglove image pacing enabled: latency="
              << options.image_pacing_latency_ms << " ms, queue_depth="
              << options.image_pacing_queue_depth
              << ", transport=TCP_NODELAY"
              << " (display only; SDK receive remains unpaced)\n";
  }

  std::uint64_t last_pacing_startup_discarded = 0;
  std::uint64_t last_pacing_dropped = 0;
  std::uint64_t last_pacing_rejected = 0;
  std::uint64_t last_pacing_publish_failures = 0;
  std::map<std::string, std::uint64_t> last_topic_pacing_dropped;

  auto recording = std::make_shared<RecordingSession>();
  std::map<orbvi_sdk::StreamId, orbvi_sdk::SubscriptionHandle>
      stream_subscriptions;
  std::map<orbvi_sdk::StreamId, std::uint64_t>
      last_sdk_receive_dropped;
  std::optional<orbvi_sdk::DepthSubscriptionHandle> depth_subscription;
  std::optional<orbvi_sdk::SubscriptionHandle>
      depth_panorama_subscription;
  std::uint64_t last_depth_receive_dropped = 0;
  std::uint64_t last_depth_panorama_receive_dropped = 0;
  bool depth_includes_source_disparity = false;
  bool depth_includes_visual_cloud = false;
  bool depth_includes_panorama = false;
  auto stream_error_count = std::make_shared<std::atomic_uint64_t>(0);
  const auto stop_stream_subscriptions =
      [&stream_subscriptions,
       &last_sdk_receive_dropped,
       &depth_subscription,
       &depth_panorama_subscription,
       &last_depth_receive_dropped,
       &last_depth_panorama_receive_dropped,
       &depth_includes_source_disparity,
       &depth_includes_visual_cloud,
       &depth_includes_panorama]() {
    for (auto& entry : stream_subscriptions) {
      entry.second.stop();
    }
    stream_subscriptions.clear();
    last_sdk_receive_dropped.clear();
    if (depth_subscription.has_value()) {
      depth_subscription->stop();
      depth_subscription.reset();
      last_depth_receive_dropped = 0;
    }
    if (depth_panorama_subscription.has_value()) {
      depth_panorama_subscription->stop();
      depth_panorama_subscription.reset();
      last_depth_panorama_receive_dropped = 0;
    }
    depth_includes_source_disparity = false;
    depth_includes_visual_cloud = false;
    depth_includes_panorama = false;
  };

  struct StreamCandidate {
    orbvi_sdk::StreamId id;
    const char* status_id;
    orbvi_studio::StreamDemand demand;
  };
  const StreamCandidate candidates[] = {
      {
          orbvi_sdk::StreamId::RawFisheye,
          "raw_fisheye",
          orbvi_studio::StreamDemand::RawFisheye,
      },
      {
          orbvi_sdk::StreamId::RectifiedFisheye,
          "rectified_fisheye",
          orbvi_studio::StreamDemand::RectifiedFisheye,
      },
      {
          orbvi_sdk::StreamId::Imu,
          "imu",
          orbvi_studio::StreamDemand::Imu,
      },
      {
          orbvi_sdk::StreamId::LidarPointCloud,
          "lidar_point_cloud",
          orbvi_studio::StreamDemand::LidarPointCloud,
      },
      {
          orbvi_sdk::StreamId::RegisteredCloud,
          "registered_cloud",
          orbvi_studio::StreamDemand::RegisteredCloud,
      },
      {
          orbvi_sdk::StreamId::LidarImu,
          "lidar_imu",
          orbvi_studio::StreamDemand::LidarImu,
      },
      {
          orbvi_sdk::StreamId::PredictedPose,
          "predicted_pose",
          orbvi_studio::StreamDemand::PredictedPose,
      },
      {
          orbvi_sdk::StreamId::OptimizedPose,
          "optimized_pose",
          orbvi_studio::StreamDemand::OptimizedPose,
      },
      {
          orbvi_sdk::StreamId::PanoDisplay,
          "pano_display",
          orbvi_studio::StreamDemand::PanoDisplay,
      },
      {
          orbvi_sdk::StreamId::BevDisplay,
          "bev_display",
          orbvi_studio::StreamDemand::BevDisplay,
      },
      {
          orbvi_sdk::StreamId::Disparity,
          "disparity",
          orbvi_studio::StreamDemand::Disparity,
      },
  };

  const auto stop_unrequested_stream_subscriptions =
      [&stream_subscriptions,
       &last_sdk_receive_dropped,
       &depth_subscription,
       &depth_panorama_subscription,
       &last_depth_receive_dropped,
       &last_depth_panorama_receive_dropped,
       &depth_includes_source_disparity,
       &depth_includes_visual_cloud,
       &depth_includes_panorama,
       &candidates,
       &sink, &recording, &options]() {
        for (const auto& candidate : candidates) {
          auto subscription = stream_subscriptions.find(candidate.id);
          bool requested = sink->stream_requested(candidate.demand) ||
              (recording->active() &&
               RecordingRequiresStream(
                   options.device_endpoint.transport, candidate.id));
          if (options.device_endpoint.transport == DeviceTransport::Uvc &&
              candidate.id != orbvi_sdk::StreamId::RawFisheye) requested = false;
          if (candidate.id == orbvi_sdk::StreamId::Disparity &&
              sink->stream_requested(
                  orbvi_studio::StreamDemand::Depth)) {
            requested = false;
          }
          if (!requested &&
              subscription != stream_subscriptions.end()) {
            subscription->second.stop();
            stream_subscriptions.erase(subscription);
            last_sdk_receive_dropped.erase(candidate.id);
            std::cout << "Stopped SDK stream "
                      << orbvi_sdk::ToString(candidate.id) << '\n';
          }
        }

        const bool visual_cloud_requested =
            sink->topic_requested("/orbvi/depth/points");
        const bool depth_map_requested =
            visual_cloud_requested ||
            sink->topic_requested("/orbvi/depth/image") ||
            orbvi_studio::AnyScalarTileRequested(sink.get(), "/orbvi/depth");
        const bool disparity_requested =
            sink->stream_requested(
                orbvi_studio::StreamDemand::Disparity);
        const bool depth_panorama_requested =
            sink->topic_requested("/orbvi/depth/panorama");
        const bool source_disparity_required =
            disparity_requested || depth_panorama_requested ||
            visual_cloud_requested;
        if (depth_subscription.has_value() &&
            (!depth_map_requested ||
             depth_includes_source_disparity !=
                 source_disparity_required ||
             depth_includes_visual_cloud != visual_cloud_requested ||
             depth_includes_panorama != depth_panorama_requested)) {
          depth_subscription->stop();
          depth_subscription.reset();
          last_depth_receive_dropped = 0;
          depth_includes_source_disparity = false;
          depth_includes_visual_cloud = false;
          depth_includes_panorama = false;
          std::cout << "Stopped SDK depth map\n";
        }
        if (depth_panorama_subscription.has_value() &&
            (!depth_panorama_requested ||
             depth_map_requested)) {
          depth_panorama_subscription->stop();
          depth_panorama_subscription.reset();
          last_depth_panorama_receive_dropped = 0;
          std::cout
              << "Stopped SDK direct depth panorama\n";
        }
      };

  const auto reconcile_stream_subscriptions =
      [&](const orbvi_studio::DeviceSnapshot& snapshot)
          -> StreamReconcileResult {
        if (options.once || options.status_only) {
          return StreamReconcileResult::Ok();
        }

        stop_unrequested_stream_subscriptions();
        const bool uvc_only =
            options.device_endpoint.transport == DeviceTransport::Uvc;

        for (auto it = stream_subscriptions.begin(); it != stream_subscriptions.end();) {
          if (it->second.active()) {
            ++it;
            continue;
          }
          const auto reason = it->second.report().error;
          std::cerr << "SDK stream stopped: " << orbvi_sdk::ToString(it->first)
                    << ", reason=" << reason << '\n';
          const bool recording_interrupted = recording->active() &&
              RecordingRequiresStream(options.device_endpoint.transport, it->first);
          it->second.stop();
          last_sdk_receive_dropped.erase(it->first);
          it = stream_subscriptions.erase(it);
          if (uvc_only || recording_interrupted) {
            auto failure = StreamReconcileResult::FromSdk(
                uvc_only ? "原始鱼眼" : "录制数据流",
                uvc_only ? orbvi_sdk::SdkErrorCode::ImageTransportUnavailable
                         : orbvi_sdk::SdkErrorCode::ConnectionFailed,
                "", reason.empty() ? "SDK stream stopped" : reason);
            failure.reconnect_required = true;
            return failure;
          }
        }
        if (RemoveInactiveSubscription(&depth_subscription)) {
          last_depth_receive_dropped = 0;
          depth_includes_source_disparity = false;
          depth_includes_visual_cloud = false;
          depth_includes_panorama = false;
          std::cerr << "SDK depth subscription stopped; scheduling restart\n";
        }
        if (RemoveInactiveSubscription(&depth_panorama_subscription)) {
          last_depth_panorama_receive_dropped = 0;
          std::cerr << "SDK depth panorama subscription stopped; scheduling restart\n";
        }

        orbvi_sdk::SubscribeOptions subscribe_options;
        subscribe_options.decode_policy.mode = orbvi_sdk::DecodeMode::RawOnly;
        subscribe_options.max_receive_queue_depth =
            options.sdk_receive_queue_depth;
        subscribe_options.first_frame_timeout_ms = 5000;
        subscribe_options.require_streaming_transport = true;
        subscribe_options.allow_sample_endpoint_fallback = false;

        const auto on_frame =
            [sink_pointer = sink.get(), stream_error_count, recording,
             identity_mode = options.device_endpoint.transport == DeviceTransport::Uvc
                 ? ImageIdentityMode::UvcDiagnostic : ImageIdentityMode::DeviceContract](
                const orbvi_sdk::FrameDelivery& delivery) {
              // The SDK recorder accepts original RawFisheye/IMU deliveries only.
              // Other streams may still be subscribed for the live image page.
              if (delivery.frame.header.stream_id == orbvi_sdk::StreamId::RawFisheye ||
                  delivery.frame.header.stream_id == orbvi_sdk::StreamId::Imu) {
                recording->Record(delivery);
              }
              const auto frame = delivery.frame.view();
              if (frame.stream_id == orbvi_sdk::StreamId::RawFisheye ||
                  frame.stream_id ==
                      orbvi_sdk::StreamId::RectifiedFisheye ||
                  frame.stream_id == orbvi_sdk::StreamId::PanoDisplay ||
                  frame.stream_id == orbvi_sdk::StreamId::BevDisplay) {
                const auto mapped = orbvi_studio::MapCompressedImages(
                    frame,
                    [sink_pointer](const std::string& topic) {
                      return sink_pointer->topic_requested(topic);
                    }, identity_mode);
                if (!mapped.error.empty()) {
                  const auto count = ++(*stream_error_count);
                  if (count == 1 || count % 100 == 0) {
                    std::cerr << "Image mapping warning (" << count
                              << "): " << mapped.error << '\n';
                  }
                }
                for (const auto& image : mapped.images) {
                  if (!sink_pointer->topic_requested(image.topic)) {
                    continue;
                  }
                  const auto published = sink_pointer->PublishImage(image);
                  if (!published.ok) {
                    const auto count = ++(*stream_error_count);
                    if (count == 1 || count % 100 == 0) {
                      std::cerr << "Image publication warning (" << count
                                << "): " << published.error << '\n';
                    }
                  }
                }
                return;
              }

              if (frame.stream_id == orbvi_sdk::StreamId::Imu ||
                  frame.stream_id == orbvi_sdk::StreamId::LidarImu) {
                const auto mapped = orbvi_studio::MapImuFrame(frame);
                if (!mapped.error.empty() || !mapped.message.has_value()) {
                  const auto count = ++(*stream_error_count);
                  if (count == 1 || count % 100 == 0) {
                    std::cerr << "IMU mapping warning (" << count
                              << "): " << mapped.error << '\n';
                  }
                  return;
                }
                if (!sink_pointer->topic_requested(
                        mapped.message->topic)) {
                  return;
                }
                const auto published =
                    sink_pointer->Publish(*mapped.message);
                if (!published.ok) {
                  const auto count = ++(*stream_error_count);
                  if (count == 1 || count % 100 == 0) {
                    std::cerr << "IMU publication warning (" << count
                              << "): " << published.error << '\n';
                  }
                }
                return;
              }

              if (frame.stream_id == orbvi_sdk::StreamId::LidarPointCloud ||
                  frame.stream_id == orbvi_sdk::StreamId::RegisteredCloud) {
                const auto mapped = frame.stream_id == orbvi_sdk::StreamId::RegisteredCloud
                    ? orbvi_studio::MapRegisteredCloudFrame(frame)
                    : orbvi_studio::MapPointCloudFrame(frame);
                if (!mapped.error.empty() ||
                    !mapped.point_cloud.has_value()) {
                  const auto count = ++(*stream_error_count);
                  if (count == 1 || count % 100 == 0) {
                    std::cerr << "Point cloud mapping warning ("
                              << count << "): " << mapped.error << '\n';
                  }
                  return;
                }
                if (!sink_pointer->topic_requested(
                        mapped.point_cloud->topic)) {
                  return;
                }
                const auto published =
                    sink_pointer->PublishPointCloud(*mapped.point_cloud);
                if (!published.ok) {
                  const auto count = ++(*stream_error_count);
                  if (count == 1 || count % 100 == 0) {
                    std::cerr << "Point cloud publication warning ("
                              << count << "): " << published.error << '\n';
                  }
                }
                return;
              }

              if (orbvi_sdk::IsPoseStream(frame.stream_id)) {
                const auto mapped = orbvi_studio::MapVioFrame(frame);
                if (!mapped.error.empty() || !mapped.pose.has_value() ||
                    !mapped.odometry.has_value()) {
                  const auto count = ++(*stream_error_count);
                  if (count == 1 || count % 100 == 0) {
                    std::cerr << "VIO mapping warning (" << count
                              << "): " << mapped.error << '\n';
                  }
                  return;
                }
                auto pose_published =
                    orbvi_studio::PublishResult::Success();
                auto odometry_published =
                    orbvi_studio::PublishResult::Success();
                if (sink_pointer->topic_requested(mapped.pose->topic)) {
                  pose_published =
                      sink_pointer->PublishPose(*mapped.pose);
                }
                if (sink_pointer->topic_requested(
                        mapped.odometry->topic)) {
                  odometry_published =
                      sink_pointer->Publish(*mapped.odometry);
                }
                if (!pose_published.ok || !odometry_published.ok) {
                  const auto count = ++(*stream_error_count);
                  if (count == 1 || count % 100 == 0) {
                    std::cerr << "VIO publication warning (" << count
                              << "): "
                              << (!pose_published.ok
                                      ? pose_published.error
                                      : odometry_published.error)
                              << '\n';
                  }
                }
                return;
              }

              if (frame.stream_id == orbvi_sdk::StreamId::Disparity) {
                const auto mapped =
                    orbvi_studio::MapDisparityFrame(frame);
                if (!mapped.error.empty() || !mapped.image.has_value()) {
                  const auto count = ++(*stream_error_count);
                  if (count == 1 || count % 100 == 0) {
                    std::cerr << "Disparity mapping warning ("
                              << count << "): " << mapped.error << '\n';
                  }
                  return;
                }
                orbvi_studio::PublishRequestedScalarTiles(
                    sink_pointer, *mapped.image, frame.metadata);
                if (!sink_pointer->topic_requested(
                        mapped.image->topic)) {
                  return;
                }
                const auto published =
                    sink_pointer->PublishRawImage(*mapped.image);
                if (!published.ok) {
                  const auto count = ++(*stream_error_count);
                  if (count == 1 || count % 100 == 0) {
                    std::cerr << "Disparity publication warning ("
                              << count << "): " << published.error << '\n';
                  }
                }
                return;
              }

              const auto count = ++(*stream_error_count);
              if (count == 1 || count % 100 == 0) {
                std::cerr << "Unsupported SDK frame ("
                          << count << "): "
                          << orbvi_sdk::ToString(frame.stream_id) << '\n';
              }
            };

        StreamReconcileResult first_warning;
        for (const auto& candidate : candidates) {
          auto subscription = stream_subscriptions.find(candidate.id);
          bool requested = sink->stream_requested(candidate.demand) ||
              (recording->active() &&
               RecordingRequiresStream(
                   options.device_endpoint.transport, candidate.id));
          if (options.device_endpoint.transport == DeviceTransport::Uvc &&
              candidate.id != orbvi_sdk::StreamId::RawFisheye) requested = false;
          if (candidate.id == orbvi_sdk::StreamId::Disparity &&
              sink->stream_requested(
                  orbvi_studio::StreamDemand::Depth)) {
            requested = false;
          }
          if (!requested) {
            continue;
          }
          if (!orbvi_studio::ShouldActivateStream(
                  snapshot, candidate.status_id) ||
              subscription != stream_subscriptions.end()) {
            continue;
          }
          auto subscribed =
              stream_client->Subscribe(
                  candidate.id, subscribe_options, on_frame);
          if (!subscribed.ok) {
            auto failure = StreamReconcileResult::FromSdk(
                StreamDisplayName(candidate.id), subscribed.error_code,
                subscribed.error,
                std::string(orbvi_sdk::ToString(candidate.id)) +
                    ": " + subscribed.error);
            // RAW is the only health signal for a UVC-only session.
            if (uvc_only || failure.reconnect_required) {
              failure.reconnect_required = true;
              return failure;
            }
            if (first_warning.warning.empty()) {
              first_warning = std::move(failure);
            }
            const auto count = ++(*stream_error_count);
            if (count == 1 || count % 100 == 0) {
              std::cerr << "Stream subscription warning (" << count
                        << "): " << orbvi_sdk::ToString(candidate.id)
                        << ": " << subscribed.error << '\n';
            }
            continue;
          }
          stream_subscriptions.emplace(
              candidate.id, std::move(subscribed.value));
          std::cout << "Subscribed SDK stream "
                    << orbvi_sdk::ToString(candidate.id) << '\n';
        }

        const bool visual_cloud_requested =
            sink->topic_requested("/orbvi/depth/points");
        const bool depth_map_requested =
            visual_cloud_requested ||
            sink->topic_requested("/orbvi/depth/image") ||
            orbvi_studio::AnyScalarTileRequested(sink.get(), "/orbvi/depth");
        const bool disparity_requested =
            sink->stream_requested(
                orbvi_studio::StreamDemand::Disparity);
        const bool depth_panorama_requested =
            sink->topic_requested("/orbvi/depth/panorama");
        const bool source_disparity_required =
            disparity_requested || depth_panorama_requested ||
            visual_cloud_requested;
        if (depth_map_requested &&
            orbvi_studio::ShouldActivateStream(
                snapshot, "disparity") &&
            !depth_subscription.has_value()) {
          orbvi_sdk::DepthSubscribeOptions depth_options;
          depth_options.depth.output_format =
              orbvi_sdk::DepthPixelFormat::Float32Meters;
          depth_options.depth.include_source_disparity =
              source_disparity_required;
          depth_options.max_receive_queue_depth =
              options.sdk_receive_queue_depth;
          depth_options.first_frame_timeout_ms = 5000;
          depth_options.require_streaming_transport = true;
          depth_options.allow_sample_endpoint_fallback = false;

          std::function<void(const orbvi_sdk::FrameView&)>
              publish_depth_panorama;
          if (depth_panorama_requested) {
            auto callback = MakeDepthPanoramaCallback(
                *stream_client, *sink, stream_error_count);
            if (!callback.error.empty()) {
              return StreamReconcileResult::FromSdk(
                  "深度全景",
                  callback.error_code,
                  callback.error,
                  callback.error);
            }
            publish_depth_panorama =
                std::move(callback.callback);
          }

          std::function<void(const orbvi_sdk::FrameView&)>
              publish_visual_cloud;
          if (visual_cloud_requested) {
            const auto calibration_status = stream_client->GetCalibration();
            if (!calibration_status.ok) {
              return StreamReconcileResult::FromSdk(
                  "视觉点云", calibration_status.error_code,
                  calibration_status.error, calibration_status.error);
            }
            auto calibration = orbvi_sdk::MakeDepthCalibration(
                calibration_status.value);
            if (!calibration.ok()) {
              return StreamReconcileResult::FromSdk(
                  "视觉点云", calibration.error().code,
                  calibration.error().message, calibration.error().message);
            }
            auto shared_calibration =
                std::make_shared<const orbvi_sdk::DepthCalibration>(
                    std::move(calibration.value()));
            publish_visual_cloud =
                [sink_pointer = sink.get(), stream_error_count,
                 shared_calibration](const orbvi_sdk::FrameView& frame) {
                  if (!sink_pointer->topic_requested(
                          "/orbvi/depth/points")) {
                    return;
                  }
                  orbvi_sdk::PointCloudGenerationOptions options;
                  options.sample_stride = 4;
                  auto generated = orbvi_sdk::GeneratePointCloud(
                      frame, *shared_calibration, options);
                  if (!generated.ok()) {
                    const auto count = ++(*stream_error_count);
                    if (count == 1 || count % 100 == 0) {
                      std::cerr << "Visual point cloud generation warning ("
                                << count << "): "
                                << generated.error().message << '\n';
                    }
                    return;
                  }
                  const auto mapped = orbvi_studio::MapVisualPointCloud(
                      generated.value());
                  if (!mapped.error.empty() ||
                      !mapped.point_cloud.has_value() ||
                      mapped.point_cloud->points.empty()) {
                    return;
                  }
                  const auto published = sink_pointer->PublishPointCloud(
                      *mapped.point_cloud);
                  if (!published.ok) {
                    const auto count = ++(*stream_error_count);
                    if (count == 1 || count % 100 == 0) {
                      std::cerr << "Visual point cloud publication warning ("
                                << count << "): " << published.error << '\n';
                    }
                  }
                };
          }

          const auto on_depth =
              [
                  sink_pointer = sink.get(),
                  stream_error_count,
                  publish_depth_panorama,
                  publish_visual_cloud](
                  const orbvi_sdk::DepthFrameDelivery& delivery) {
                if (delivery.source_disparity.has_value() &&
                    (sink_pointer->topic_requested("/orbvi/disparity/image") ||
                     orbvi_studio::AnyScalarTileRequested(
                         sink_pointer, "/orbvi/disparity"))) {
                  const auto disparity =
                      orbvi_studio::MapDisparityFrame(
                          delivery.source_disparity->view());
                  if (!disparity.error.empty() ||
                      !disparity.image.has_value()) {
                    const auto count = ++(*stream_error_count);
                    if (count == 1 || count % 100 == 0) {
                      std::cerr << "Disparity mapping warning ("
                                << count << "): " << disparity.error << '\n';
                    }
                  } else {
                    orbvi_studio::PublishRequestedScalarTiles(
                        sink_pointer, *disparity.image,
                        delivery.source_disparity->view().metadata);
                    if (sink_pointer->topic_requested(disparity.image->topic)) {
                      const auto published =
                          sink_pointer->PublishRawImage(*disparity.image);
                      if (!published.ok) {
                        const auto count = ++(*stream_error_count);
                        if (count == 1 || count % 100 == 0) {
                          std::cerr << "Disparity publication warning ("
                                    << count << "): " << published.error << '\n';
                        }
                      }
                    }
                  }
                }

                if (sink_pointer->topic_requested(
                        "/orbvi/depth/image") ||
                    orbvi_studio::AnyScalarTileRequested(
                        sink_pointer, "/orbvi/depth")) {
                  const auto depth =
                      orbvi_studio::MapDepthMap(
                          delivery.depth.view());
                  if (!depth.error.empty() ||
                      !depth.image.has_value()) {
                    const auto count = ++(*stream_error_count);
                    if (count == 1 || count % 100 == 0) {
                      std::cerr << "Depth mapping warning ("
                                << count << "): "
                                << depth.error << '\n';
                    }
                  } else {
                    orbvi_studio::PublishRequestedScalarTiles(
                        sink_pointer, *depth.image, delivery.depth.view().metadata);
                    if (sink_pointer->topic_requested(depth.image->topic)) {
                      const auto published =
                          sink_pointer->PublishRawImage(*depth.image);
                      if (!published.ok) {
                        const auto count = ++(*stream_error_count);
                        if (count == 1 || count % 100 == 0) {
                          std::cerr << "Depth publication warning ("
                                    << count << "): " << published.error << '\n';
                        }
                      }
                    }
                  }
                }

                if (publish_visual_cloud &&
                    delivery.source_disparity.has_value()) {
                  publish_visual_cloud(
                      delivery.source_disparity->view());
                }

                if (publish_depth_panorama &&
                    delivery.source_disparity.has_value()) {
                  publish_depth_panorama(
                      delivery.source_disparity->view());
                }
              };
          auto subscription =
              stream_client->SubscribeDepthMap(
                  depth_options, std::move(on_depth));
          if (!subscription.ok) {
            if (StreamStartRequiresReconnect(subscription.error)) {
              return StreamReconcileResult::FromSdk(
                  "深度图", subscription.error_code, subscription.error,
                  subscription.error);
            }
            if (first_warning.warning.empty()) {
              first_warning = StreamReconcileResult::FromSdk(
                  "深度图",
                  subscription.error_code,
                  subscription.error,
                  "depth: " + subscription.error);
            }
            const auto count = ++(*stream_error_count);
            if (count == 1 || count % 100 == 0) {
              std::cerr << "Depth subscription warning (" << count
                        << "): " << subscription.error << '\n';
            }
          } else {
            depth_subscription.emplace(std::move(subscription.value));
            depth_includes_source_disparity =
                source_disparity_required;
            depth_includes_visual_cloud = visual_cloud_requested;
            depth_includes_panorama = depth_panorama_requested;
            std::cout << "Subscribed SDK depth map"
                      << (source_disparity_required
                              ? " with source disparity"
                              : "")
                      << '\n';
          }
        }

        if (depth_panorama_requested &&
            !depth_map_requested &&
            orbvi_studio::ShouldActivateStream(
                snapshot, "disparity") &&
            !depth_panorama_subscription.has_value()) {
          auto callback = MakeDepthPanoramaCallback(
              *stream_client, *sink, stream_error_count);
          if (!callback.error.empty()) {
            return StreamReconcileResult::FromSdk(
                "深度全景",
                callback.error_code,
                callback.error,
                callback.error);
          }
          const auto on_panorama_disparity =
              [
                  on_frame,
                  publish_depth_panorama =
                      std::move(callback.callback)](
                  const orbvi_sdk::FrameDelivery& delivery) {
                on_frame(delivery);
                publish_depth_panorama(delivery.frame.view());
              };
          auto subscription = stream_client->Subscribe(
              orbvi_sdk::StreamId::Disparity,
              subscribe_options,
              std::move(on_panorama_disparity));
          if (!subscription.ok) {
            if (StreamStartRequiresReconnect(subscription.error)) {
              return StreamReconcileResult::FromSdk(
                  "深度全景", subscription.error_code, subscription.error,
                  subscription.error);
            }
            if (first_warning.warning.empty()) {
              first_warning = StreamReconcileResult::FromSdk(
                  "深度全景",
                  subscription.error_code,
                  subscription.error,
                  "depth panorama: " + subscription.error);
            }
            const auto count = ++(*stream_error_count);
            if (count == 1 || count % 100 == 0) {
              std::cerr
                  << "Depth panorama subscription warning ("
                  << count << "): "
                  << subscription.error << '\n';
            }
          } else {
            depth_panorama_subscription.emplace(
                std::move(subscription.value));
            std::cout
                << "Subscribed SDK direct depth panorama\n";
          }
        }
        return first_warning;
      };

  const auto bridge_started_at_ns = NowEpochNanoseconds();
  const auto bridge_instance_id =
      std::string("orbvi-") + std::to_string(bridge_started_at_ns);
  std::atomic_uint64_t bridge_health_sequence{0};
  DeviceConnectionLifecycle lifecycle(
      options.device_endpoint,
      {
          std::chrono::milliseconds(options.interval_ms),
          std::chrono::seconds(10),
          3,
      });
  std::mutex health_device_state_mutex;
  std::string health_device_state = lifecycle.state();
  const auto remember_health_device_state = [&]() {
    std::lock_guard<std::mutex> lock(health_device_state_mutex);
    health_device_state = lifecycle.state();
  };
  const auto publish_connection_status =
      [&](const DeviceConnectionStatus& status) {
        const auto published = sink->PublishConnectionStatus(status);
        if (!published.ok) {
          std::cerr << "Connection status publication failed: "
                    << published.error << '\n';
        }
      };
  const auto publish_bridge_health = [&]() {
    const auto timestamp_ns = NowEpochNanoseconds();
    orbvi_studio::BridgeHealth health;
    health.instance_id = bridge_instance_id;
    health.bridge_version = ORBVI_STUDIO_VERSION;
    health.sequence =
        bridge_health_sequence.fetch_add(1, std::memory_order_relaxed);
    health.started_at_ns = bridge_started_at_ns;
    health.timestamp_ns = timestamp_ns;
    health.connected_clients = sink->connected_client_count();
    {
      std::lock_guard<std::mutex> lock(health_device_state_mutex);
      health.device_state = health_device_state;
    }
    const auto published = sink->PublishBridgeHealth(health);
    if (!published.ok) {
      std::cerr << "Bridge health publication failed: "
                << published.error << '\n';
    }
  };

  const auto publish_recording_status = [&](const RecordingStatus& status) {
    const auto published = sink->PublishRecordingStatus(status);
    if (!published.ok) std::cerr << "Recording status publication failed: "
                                  << published.error << '\n';
  };
  const auto finish_recording = [&]() {
    if (recording->active())
      publish_recording_status(recording->Stop("automatic-stop"));
  };
  const auto finish_failed_recording = [&]() {
    // The SDK deactivates a recorder after a fatal I/O/startup error. Finalize
    // it here so the image page does not offer Start against a busy session.
    if (recording->active() && !recording->Status().active) finish_recording();
  };
  const auto apply_recording_command = [&]() {
    const auto command = sink->TakeRecordingCommand();
    if (!command) return;
    if (!command->ok) {
      auto rejected = recording->Status();
      rejected.state = "error";
      rejected.message = command->error;
      rejected.error_code = "INVALID_COMMAND";
      publish_recording_status(rejected);
      return;
    }
    if (command->value.action == "stop") {
      publish_recording_status(recording->Stop(command->value.request_id));
      return;
    }
    if (lifecycle.state() != "connected" || options.status_only || options.once) {
      auto rejected = recording->Status();
      rejected.request_id = command->value.request_id;
      rejected.state = "error";
      rejected.message = "请先连接设备并启用 SDK 数据流";
      rejected.error_code = "NOT_CONNECTED";
      publish_recording_status(rejected);
      return;
    }
    publish_recording_status(recording->Start(command->value,
                                             options.device_endpoint));
  };
  std::string last_poll_error;
  std::string last_stream_error;
  const auto apply_connection_command =
      [&](const DeviceConnectionCommandResult& command) -> bool {
        if (!command.ok) {
          auto rejected = lifecycle.Status(NowEpochNanoseconds());
          rejected.state = "error";
          rejected.message = "连接命令无效：" + command.error;
          publish_connection_status(rejected);
          return false;
        }
        finish_recording();
        stop_stream_subscriptions();
        if (command.value.action == "disconnect") {
          source.Disconnect();
          lifecycle.RequestDisconnect(command.value.request_id);
          remember_health_device_state();
          last_poll_error.clear();
          last_stream_error.clear();
          publish_connection_status(
              lifecycle.Status(NowEpochNanoseconds()));
          std::cout << "Disconnected ORBVI device "
                    << EndpointLabel(options.device_endpoint)
                    << '\n';
          return true;
        }
        options.device_endpoint = {command.value.host, command.value.port,
            command.value.transport, command.value.usb_vendor_id,
            command.value.usb_product_id, command.value.usb_serial,
            command.value.uvc_product};
        options.device_host = command.value.host;
        options.device_port = command.value.port;
        if (!options.endpoint_config.empty()) {
          std::string persistence_error;
          if (!orbvi_studio::SaveDeviceEndpoint(
                  options.endpoint_config,
                  options.device_endpoint,
                  &persistence_error)) {
            std::cerr << "Endpoint persistence warning: "
                      << persistence_error << '\n';
          }
        }
        auto replacement =
            make_client(options.device_endpoint);
        stream_client = replacement.get();
        source.ReplaceClient(std::move(replacement));
        source.SetEndpoint(options.device_endpoint);
        lifecycle.RequestConnect(
            command.value.request_id,
            options.device_endpoint,
            DeviceConnectionLifecycle::Clock::now());
        remember_health_device_state();
        last_poll_error.clear();
        last_stream_error.clear();
        publish_connection_status(
            lifecycle.Status(NowEpochNanoseconds()));
        std::cout << "Switching ORBVI device to "
                  << EndpointLabel(options.device_endpoint)
                  << '\n';
        return true;
      };
  publish_connection_status(lifecycle.Status(NowEpochNanoseconds()));
  publish_recording_status(recording->Status());
  BridgeHealthTicker health_ticker;
  if (options.once) {
    publish_bridge_health();
  } else {
    health_ticker.Start(publish_bridge_health);
  }
  do {
    apply_recording_command();
    finish_failed_recording();
    publish_recording_status(recording->Status());
    if (const auto command = sink->TakeDeviceConnectionCommand();
        command.has_value()) {
      apply_connection_command(*command);
    }

    if (!lifecycle.polling_enabled()) {
      // WebSocket channels do not retain the last status for late subscribers.
      publish_connection_status(lifecycle.Status(NowEpochNanoseconds()));
      if (!options.once) {
        std::this_thread::sleep_for(
            std::chrono::milliseconds(options.interval_ms));
      }
      continue;
    }

    // Stream shutdown must not depend on a successful status poll. Otherwise
    // a control-plane timeout can pin RAW processing after its last panel exits.
    if (sink->connected_client_count() == 0 && !recording->active()) {
      stop_stream_subscriptions();
    } else {
      stop_unrequested_stream_subscriptions();
    }

    if (!lifecycle.poll_due(DeviceConnectionLifecycle::Clock::now())) {
      publish_connection_status(lifecycle.Status(NowEpochNanoseconds()));
      if (!options.once) {
        std::this_thread::sleep_for(
            std::chrono::milliseconds(options.interval_ms));
      }
      continue;
    }

    if (lifecycle.BeginRetry()) {
      remember_health_device_state();
      publish_connection_status(lifecycle.Status(NowEpochNanoseconds()));
    }
    const auto result = runtime.PollOnce();
    apply_recording_command();
    if (const auto command = sink->TakeDeviceConnectionCommand();
        command.has_value() && apply_connection_command(*command)) {
      if (!lifecycle.polling_enabled()) {
        if (!options.once) {
          std::this_thread::sleep_for(
              std::chrono::milliseconds(options.interval_ms));
        }
      }
      continue;
    }
    if (!lifecycle.polling_enabled()) {
      if (!options.once) {
        std::this_thread::sleep_for(
            std::chrono::milliseconds(options.interval_ms));
      }
      continue;
    }
    if (!result.ok) {
      stop_stream_subscriptions();
      lifecycle.RecordPollFailure(
          DescribeControlPlaneError(result.error_code, result.error,
                                    options.device_endpoint.transport),
          DeviceConnectionLifecycle::Clock::now(),
          result.error_code);
      if (!lifecycle.polling_enabled()) {
        finish_recording();
        source.Disconnect();
      }
      remember_health_device_state();
      if (result.error != last_poll_error) {
        std::cerr << "Bridge poll failed (retry "
                  << lifecycle.retry_attempt() << "): "
                  << result.error << '\n';
        last_poll_error = result.error;
      }
      last_stream_error.clear();
      publish_connection_status(
          lifecycle.Status(NowEpochNanoseconds()));
      if (options.once) {
        health_ticker.Stop();
        return 1;
      }
    } else {
      if (!last_poll_error.empty()) {
        std::cout << "Bridge poll recovered\n";
        last_poll_error.clear();
      }
      const auto client_count = sink->connected_client_count();
      StreamReconcileResult stream_error;
      if (client_count == 0 && !recording->active()) {
        stop_stream_subscriptions();
      } else {
        stream_error =
            reconcile_stream_subscriptions(result.snapshot);
      }
      if (stream_error.reconnect_required) {
        stop_stream_subscriptions();
        if (recording->active()) {
          publish_recording_status(recording->StopInterrupted("automatic-stop"));
        }
        source.Disconnect();
        const auto transport = options.device_endpoint.transport;
        lifecycle.RecordPollFailure(
            transport == DeviceTransport::Uvc
                ? DescribeControlPlaneError(stream_error.error_code,
                                            stream_error.log_error, transport)
                : "数据流启动结果不确定，正在重新连接设备",
            DeviceConnectionLifecycle::Clock::now(), stream_error.error_code);
        remember_health_device_state();
        publish_connection_status(lifecycle.Status(NowEpochNanoseconds()));
        std::cerr << "SDK session reconnect required: " << stream_error.log_error << '\n';
        continue;
      }
      if (!stream_error.log_error.empty() &&
          stream_error.log_error != last_stream_error) {
        std::cerr << "Stream subscription degraded: "
                  << stream_error.log_error << '\n';
      } else if (
          stream_error.log_error.empty() &&
          !last_stream_error.empty()) {
        std::cout << "Stream subscriptions recovered\n";
      }
      last_stream_error = stream_error.log_error;
      lifecycle.RecordPollSuccess(
          stream_error.warning.empty()
              ? (client_count == 0
                     ? "设备已连接，等待 Foxglove 客户端"
                     : "设备已连接，状态和数据流正常")
              : stream_error.warning,
          stream_error.error_code);
      remember_health_device_state();
      publish_connection_status(
          lifecycle.Status(NowEpochNanoseconds()));
    }

    finish_failed_recording();
    publish_recording_status(recording->Status());
    const auto pacing = sink->image_pacing_status();
    if (pacing.startup_discarded != last_pacing_startup_discarded ||
        pacing.dropped != last_pacing_dropped ||
        pacing.rejected != last_pacing_rejected ||
        pacing.publish_failures != last_pacing_publish_failures) {
      std::cerr << "Foxglove image pacing status: startup_discarded="
                << pacing.startup_discarded
                << ", steady_dropped=" << pacing.dropped
                << ", rejected=" << pacing.rejected
                << ", publish_failures=" << pacing.publish_failures
                << '\n';
      last_pacing_startup_discarded = pacing.startup_discarded;
      last_pacing_dropped = pacing.dropped;
      last_pacing_rejected = pacing.rejected;
      last_pacing_publish_failures = pacing.publish_failures;
    }
    for (const auto& topic : pacing.topics) {
      auto& last_dropped = last_topic_pacing_dropped[topic.name];
      if (topic.dropped != last_dropped) {
        std::cerr << "Foxglove image pacing topic status: topic="
                  << topic.name
                  << ", startup_discarded="
                  << topic.startup_discarded
                  << ", steady_dropped=" << topic.dropped
                  << ", delta=" << (topic.dropped - last_dropped)
                  << ", rejected=" << topic.rejected << '\n';
        last_dropped = topic.dropped;
      }
    }

    for (const auto& entry : stream_subscriptions) {
      const auto stats = entry.second.stats();
      auto& last_dropped = last_sdk_receive_dropped[entry.first];
      if (stats.dropped_frames != last_dropped) {
        std::cerr << "SDK receive queue status: stream="
                  << orbvi_sdk::ToString(entry.first)
                  << ", dropped=" << stats.dropped_frames
                  << ", delta=" << (stats.dropped_frames - last_dropped)
                  << ", queue_depth=" << stats.receive_queue_depth
                  << ", overflow_action=" << stats.overflow_action
                  << '\n';
        last_dropped = stats.dropped_frames;
      }
    }
    if (depth_subscription.has_value()) {
      const auto stats = depth_subscription->stats();
      if (stats.dropped_frames != last_depth_receive_dropped) {
        std::cerr << "SDK receive queue status: stream=depth_map"
                  << ", dropped=" << stats.dropped_frames
                  << ", delta="
                  << (stats.dropped_frames - last_depth_receive_dropped)
                  << '\n';
        last_depth_receive_dropped = stats.dropped_frames;
      }
    }
    if (depth_panorama_subscription.has_value()) {
      const auto stats = depth_panorama_subscription->stats();
      if (stats.dropped_frames !=
          last_depth_panorama_receive_dropped) {
        std::cerr
            << "SDK receive queue status: stream=depth_panorama_source"
            << ", dropped=" << stats.dropped_frames
            << ", delta="
            << (stats.dropped_frames -
                last_depth_panorama_receive_dropped)
            << ", queue_depth=" << stats.receive_queue_depth
            << ", overflow_action=" << stats.overflow_action
            << '\n';
        last_depth_panorama_receive_dropped = stats.dropped_frames;
      }
    }

    if (!options.once) {
      std::this_thread::sleep_for(
          std::chrono::milliseconds(options.interval_ms));
    }
  } while (
      !options.once &&
      (!stop_requested || !stop_requested()));

  health_ticker.Stop();
  finish_recording();
  stop_stream_subscriptions();
  return 0;
}

}  // namespace orbvi_studio
