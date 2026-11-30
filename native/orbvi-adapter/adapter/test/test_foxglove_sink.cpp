#include "orbvi_studio/foxglove_sink.hpp"

#include <cstdlib>
#include <iostream>
#include <string>
#include <thread>
#include <vector>

#include "orbvi_studio/message_mapper.hpp"

namespace {

void Expect(bool condition, const std::string& message) {
  if (!condition) {
    std::cerr << "FAIL: " << message << '\n';
    std::exit(1);
  }
}

}  // namespace

int main() {
  std::string error;
#if ORBVI_STUDIO_TRANSPORT_TCP_NODELAY
  auto invalid_paced_sink = orbvi_studio::FoxgloveSdkSink::Create(
      {"127.0.0.1", 0, "ORBVI invalid paced test bridge", 150, 0}, &error);
  Expect(invalid_paced_sink == nullptr, "zero-depth pacing must fail closed");
  Expect(
      error == "image pacing queue depth must be greater than zero",
      "invalid pacing configuration should report its cause");
  error.clear();
  auto paced_sink = orbvi_studio::FoxgloveSdkSink::Create(
      {"127.0.0.1", 0, "ORBVI paced test bridge", 150, 8}, &error);
  Expect(paced_sink != nullptr, "paced sink should start: " + error);
  const auto pacing_status = paced_sink->image_pacing_status();
  Expect(pacing_status.enabled, "configured image pacing should be enabled");
  Expect(pacing_status.latency_ms == 150, "pacing latency was not retained");
  Expect(pacing_status.max_queue_depth == 8, "pacing depth was not retained");
  Expect(pacing_status.startup_discarded == 0, "unexpected startup discard");
  Expect(pacing_status.topics.empty(), "idle topics should not report pacing faults");
  orbvi_studio::CompressedImageFrame paced_image;
  paced_image.topic = "/orbvi/rectified/front/left/image/compressed";
  paced_image.frame_id = "orbvi/rectified/front/left";
  paced_image.timestamp_ns = 1'750'000'000'000'000'000ULL;
  paced_image.data = {0xff, 0xd8, 0xff, 0xd9};
  Expect(
      paced_sink->PublishImage(paced_image).ok,
      "paced image should be accepted asynchronously");
  Expect(
      !paced_sink->PublishImage(paced_image).ok,
      "duplicate paced image timestamp must fail closed");
  Expect(
      paced_sink->image_pacing_status().rejected == 1,
      "paced sink should expose rejected timestamps");
#else
  auto unavailable_paced_sink = orbvi_studio::FoxgloveSdkSink::Create(
      {"127.0.0.1", 0, "ORBVI unavailable paced test bridge", 150, 8},
      &error);
  Expect(
      unavailable_paced_sink == nullptr,
      "pacing must fail closed without the TCP_NODELAY transport patch");
  Expect(
      error == "image pacing requires TCP_NODELAY-patched Foxglove SDK",
      "missing transport patch should report its cause");
  error.clear();
#endif

  auto sink = orbvi_studio::FoxgloveSdkSink::Create(
      {"127.0.0.1", 0, "ORBVI test bridge"}, &error);
  Expect(sink != nullptr, "sink should start: " + error);
  Expect(sink->port() != 0, "port zero should resolve to an available port");
  Expect(
      sink->connected_client_count() == 0,
      "sink should start without connected Foxglove clients");

  orbvi_studio::DeviceSnapshot snapshot;
  snapshot.device_name = "ORBVI-TEST";
  snapshot.state = "READY";
  snapshot.timestamp_ns = 1'750'000'000'000'000'000ULL;

  const auto result =
      sink->Publish(orbvi_studio::EncodeDeviceStatus(snapshot));
  Expect(result.ok, "status publish should succeed: " + result.error);

  orbvi_studio::EncodedMessage imu;
  imu.topic = "/orbvi/imu/data";
  imu.schema_name = "orbvi.Imu";
  imu.schema = R"({"title":"orbvi.Imu","type":"object"})";
  imu.payload = "{}";
  imu.timestamp_ns = snapshot.timestamp_ns;
  const auto imu_advertise_result = sink->Advertise(imu);
  Expect(
      imu_advertise_result.ok,
      "custom SDK telemetry advertise should succeed: " +
          imu_advertise_result.error);
  const auto imu_result = sink->Publish(imu);
  Expect(
      imu_result.ok,
      "custom SDK telemetry publish should succeed: " + imu_result.error);

  orbvi_studio::CompressedImageFrame image;
  image.topic = "/orbvi/raw/camera_3/image/compressed";
  image.frame_id = "orbvi/raw/camera_3";
  image.timestamp_ns = snapshot.timestamp_ns;
  image.data = {0xff, 0xd8, 0xff, 0xd9};
  const auto image_result = sink->PublishImage(image);
  Expect(
      image_result.ok,
      "compressed image publish should succeed: " + image_result.error);

  for (const auto* name : {"front", "right", "rear", "left",
                           "port_0", "port_1", "port_2", "port_3",
                           "camera_0", "camera_1", "camera_2", "camera_3"}) {
    auto raw_image = image;
    raw_image.topic = std::string("/orbvi/raw/") + name + "/image/compressed";
    const auto published = sink->PublishImage(raw_image);
    Expect(published.ok, "resolved raw topic must be advertised: " +
                             raw_image.topic + ": " + published.error);
  }
  auto bev_image = image;
  bev_image.topic = "/orbvi/bev/image/compressed";
  bev_image.frame_id = "orbvi/bev";
  const auto bev_image_result = sink->PublishImage(bev_image);
  Expect(
      bev_image_result.ok,
      "BEV compressed image publish should succeed: " +
          bev_image_result.error);

  const std::vector<std::string> concurrent_image_topics{
      "/orbvi/rectified/front/left/image/compressed",
      "/orbvi/rectified/front/right/image/compressed",
      "/orbvi/rectified/right/left/image/compressed",
      "/orbvi/rectified/right/right/image/compressed",
      "/orbvi/rectified/rear/left/image/compressed",
      "/orbvi/rectified/rear/right/image/compressed",
      "/orbvi/rectified/left/left/image/compressed",
      "/orbvi/rectified/left/right/image/compressed",
  };
  std::vector<orbvi_studio::PublishResult> concurrent_results(
      concurrent_image_topics.size());
  std::vector<std::thread> publishers;
  publishers.reserve(concurrent_image_topics.size());
  for (std::size_t index = 0; index < concurrent_image_topics.size(); ++index) {
    publishers.emplace_back([&, index]() {
      auto concurrent_image = image;
      concurrent_image.topic = concurrent_image_topics[index];
      concurrent_image.frame_id = "orbvi/rectified";
      for (std::size_t frame = 0; frame < 32; ++frame) {
        concurrent_image.timestamp_ns = snapshot.timestamp_ns + frame;
        concurrent_results[index] = sink->PublishImage(concurrent_image);
        if (!concurrent_results[index].ok) {
          return;
        }
      }
    });
  }
  for (auto& publisher : publishers) {
    publisher.join();
  }
  for (std::size_t index = 0; index < concurrent_results.size(); ++index) {
    Expect(
        concurrent_results[index].ok,
        "concurrent compressed image publish should succeed for " +
            concurrent_image_topics[index] + ": " +
            concurrent_results[index].error);
  }

  orbvi_studio::PointCloudFrame point_cloud;
  point_cloud.topic = "/orbvi/lidar/points";
  point_cloud.frame_id = "livox_frame";
  point_cloud.timestamp_ns = snapshot.timestamp_ns;
  point_cloud.timebase_ns = snapshot.timestamp_ns;
  point_cloud.lidar_id = 1;
  point_cloud.points.push_back({
      100,
      1.0F,
      2.0F,
      3.0F,
      42,
      5,
      2,
  });
  const auto point_cloud_result = sink->PublishPointCloud(point_cloud);
  Expect(
      point_cloud_result.ok,
      "point cloud publish should succeed: " + point_cloud_result.error);

  orbvi_studio::PointCloudFrame visual_cloud;
  visual_cloud.topic = "/orbvi/depth/points";
  visual_cloud.frame_id = "base_link";
  visual_cloud.timestamp_ns = snapshot.timestamp_ns;
  visual_cloud.has_rgb = true;
  visual_cloud.points.push_back({});
  visual_cloud.points.back().x = 1.0F;
  visual_cloud.points.back().r = 12;
  visual_cloud.points.back().g = 34;
  visual_cloud.points.back().b = 56;
  const auto visual_cloud_result = sink->PublishPointCloud(visual_cloud);
  Expect(visual_cloud_result.ok,
         "visual point cloud publish should succeed: " +
             visual_cloud_result.error);

  auto registered_cloud = visual_cloud;
  registered_cloud.topic = "/orbvi/lidar/registered/points";
  registered_cloud.frame_id = "camera_init";
  registered_cloud.has_intensity = true;
  registered_cloud.points.front().intensity = 512.75F;
  const auto registered_result = sink->PublishPointCloud(registered_cloud);
  Expect(registered_result.ok, "registered RGB publish should succeed: " + registered_result.error);
  Expect(sink->PublishPointCloud(point_cloud).ok && sink->PublishPointCloud(visual_cloud).ok,
         "registered RGB must not replace either existing point cloud channel");

  orbvi_studio::PoseFrame pose;
  pose.topic = "/orbvi/vio/optimized/pose";
  pose.frame_id = "map";
  pose.timestamp_ns = snapshot.timestamp_ns;
  pose.position_x = 1.0;
  pose.position_y = 2.0;
  pose.position_z = 3.0;
  pose.orientation_w = 1.0;
  const auto pose_result = sink->PublishPose(pose);
  Expect(
      pose_result.ok,
      "pose publish should succeed: " + pose_result.error);

  orbvi_studio::RawImageFrame depth;
  depth.topic = "/orbvi/depth/image";
  depth.frame_id = "orbvi/depth";
  depth.timestamp_ns = snapshot.timestamp_ns;
  depth.width = 2;
  depth.height = 2;
  depth.step = 8;
  depth.encoding = "32FC1";
  depth.data.resize(16);
  const auto depth_result = sink->PublishRawImage(depth);
  Expect(
      depth_result.ok,
      "raw image publish should succeed: " + depth_result.error);

  orbvi_studio::DeviceConnectionStatus connection;
  connection.request_id = "startup";
  connection.host = "192.168.8.65";
  connection.port = 18088;
  connection.state = "connected";
  connection.message = "device status ready";
  connection.timestamp_ns = snapshot.timestamp_ns;
  const auto connection_result = sink->PublishConnectionStatus(connection);
  Expect(
      connection_result.ok,
      "connection status publish should succeed: " + connection_result.error);

  orbvi_studio::BridgeHealth health;
  health.instance_id = "bridge-test";
  health.bridge_version = ORBVI_STUDIO_VERSION;
  health.sequence = 1;
  health.started_at_ns = snapshot.timestamp_ns;
  health.timestamp_ns = snapshot.timestamp_ns;
  health.connected_clients = sink->connected_client_count();
  health.device_state = "connected";
  const auto health_result = sink->PublishBridgeHealth(health);
  Expect(
      health_result.ok,
      "bridge health publish should succeed: " + health_result.error);

  Expect(
      !sink->TakeDeviceConnectionCommand().has_value(),
      "connection command inbox should start empty");
  Expect(
      !sink->stream_requested(orbvi_studio::StreamDemand::RawFisheye),
      "pre-advertised stream channels should start without demand");
  return 0;
}
