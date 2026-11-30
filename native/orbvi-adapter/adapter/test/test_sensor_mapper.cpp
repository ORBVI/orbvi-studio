#include "orbvi_studio/sensor_mapper.hpp"

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <limits>
#include <string>
#include <vector>

namespace {

void Expect(bool condition, const std::string& message) {
  if (!condition) {
    std::cerr << "FAIL: " << message << '\n';
    std::exit(1);
  }
}

void AppendDouble(std::vector<std::uint8_t>* payload, double value) {
  const auto offset = payload->size();
  payload->resize(offset + sizeof(value));
  std::memcpy(payload->data() + offset, &value, sizeof(value));
}

template <typename T>
void AppendPod(std::vector<std::uint8_t>* payload, const T& value) {
  const auto offset = payload->size();
  payload->resize(offset + sizeof(value));
  std::memcpy(payload->data() + offset, &value, sizeof(value));
}

orbvi_sdk::FrameView MakeImuView(
    orbvi_sdk::StreamId stream,
    const std::vector<std::uint8_t>& payload) {
  orbvi_sdk::FrameView frame;
  frame.stream_id = stream;
  frame.format = stream == orbvi_sdk::StreamId::LidarImu
                     ? orbvi_sdk::FrameFormat::LidarImuSample
                     : orbvi_sdk::FrameFormat::ImuSample;
  frame.timestamp_ns = 1'750'000'000'123'456'789ULL;
  frame.frame_id = stream == orbvi_sdk::StreamId::LidarImu
                       ? "livox_frame"
                       : "imu_link";
  frame.payload_data = payload.data();
  frame.payload_size = payload.size();
  static const orbvi_sdk::MetadataMap metadata{
      {"payload_layout", "orbvi.protocol.v1.TimedImuSample:v1"},
      {"accel_unit", "m/s^2"}, {"gyro_unit", "rad/s"}, {"sequence", "1"}};
  frame.metadata = &metadata;
  frame.timestamp_domain = orbvi_sdk::TimestampDomain::Realtime;
  return frame;
}

void TestImuPayloadPreservesAllFields() {
  std::vector<std::uint8_t> payload;
  for (int index = 1; index <= 37; ++index) {
    AppendDouble(&payload, static_cast<double>(index) / 10.0);
  }

  const auto result = orbvi_studio::MapImuFrame(
      MakeImuView(orbvi_sdk::StreamId::Imu, payload));

  Expect(result.error.empty(), "valid IMU payload should map");
  Expect(result.message.has_value(), "valid IMU payload should produce a message");
  Expect(result.message->topic == "/orbvi/imu/data", "IMU topic should be stable");
  Expect(result.message->schema_name == "orbvi.Imu", "IMU schema should be stable");
  Expect(
      result.message->payload.find(
          "\"orientation\":{\"x\":0.1,\"y\":0.2,\"z\":0.3,\"w\":0.4}") !=
          std::string::npos,
      "orientation should preserve wire order");
  Expect(
      result.message->payload.find(
          "\"angular_velocity\":{\"x\":0.5,\"y\":0.6,\"z\":0.7}") !=
          std::string::npos,
      "angular velocity should preserve wire order");
  Expect(
      result.message->payload.find(
          "\"linear_acceleration\":{\"x\":0.8,\"y\":0.9,\"z\":1}") !=
          std::string::npos,
      "linear acceleration should preserve wire order");
  Expect(
      result.message->payload.find("\"orientation_covariance\":[1.1,1.2,1.3") !=
          std::string::npos,
      "orientation covariance should be included");
  Expect(
      result.message->payload.find("\"linear_acceleration_covariance\":[2.9,3,3.1") !=
          std::string::npos,
      "linear acceleration covariance should be included");
}

void TestImuUsesStrictSdkContract() {
  std::vector<std::uint8_t> payload;
  for (int i = 0; i < 37; ++i) AppendDouble(&payload, i == 10 ? -1.0 : 0.0);
  auto frame = MakeImuView(orbvi_sdk::StreamId::Imu, payload);
  auto mapped = orbvi_studio::MapImuFrame(frame);
  Expect(mapped.error.empty() && mapped.message->payload.find(
             "\"orientation_covariance\":[-1,0,0") != std::string::npos,
         "SDK unavailable orientation marker must remain unchanged");
  frame.metadata = nullptr;
  Expect(!orbvi_studio::MapImuFrame(frame).error.empty(), "missing IMU layout/units rejected");
  frame = MakeImuView(orbvi_sdk::StreamId::Imu, payload);
  auto metadata = *frame.metadata;
  frame.metadata = &metadata;
  metadata["accel_unit"] = "g";
  Expect(!orbvi_studio::MapImuFrame(frame).error.empty(), "non-SI units rejected, not guessed");
  metadata["accel_unit"] = "m/s^2";
  metadata["payload_layout"] = "sensor_msgs/Imu:px4_imu_sample:v1";
  frame.peer_contract = orbvi_sdk::PeerContract::Legacy0daaf911;
  Expect(!orbvi_studio::MapImuFrame(frame).error.empty(), "legacy IMU not supported");
  frame = MakeImuView(orbvi_sdk::StreamId::Imu, payload);
  frame.compression = orbvi_sdk::Compression::Jpeg;
  Expect(!orbvi_studio::MapImuFrame(frame).error.empty(), "compressed IMU rejected");
  payload.clear();
  for (int i = 0; i < 37; ++i)
    AppendDouble(&payload, i == 7 ? std::numeric_limits<double>::quiet_NaN() : 0.0);
  frame = MakeImuView(orbvi_sdk::StreamId::Imu, payload);
  Expect(!orbvi_studio::MapImuFrame(frame).error.empty(), "nonfinite IMU rejected by SDK");
}

void TestLidarImuUsesDedicatedTopic() {
  std::vector<std::uint8_t> payload;
  for (int index = 0; index < 37; ++index) {
    AppendDouble(&payload, 0.0);
  }

  const auto result = orbvi_studio::MapImuFrame(
      MakeImuView(orbvi_sdk::StreamId::LidarImu, payload));

  Expect(result.error.empty(), "valid LiDAR IMU payload should map");
  Expect(
      result.message.has_value() &&
          result.message->topic == "/orbvi/lidar/imu",
      "LiDAR IMU should use a dedicated topic");
}

void TestMid360PayloadMapsEveryPointField() {
  std::vector<std::uint8_t> payload;
  AppendPod(&payload, std::uint64_t{1'750'000'000'000'000'000ULL});
  AppendPod(&payload, std::uint32_t{2});
  payload.push_back(7);
  payload.insert(payload.end(), {0, 0, 0});

  AppendPod(&payload, std::uint32_t{100});
  AppendPod(&payload, 1.25F);
  AppendPod(&payload, -2.5F);
  AppendPod(&payload, 3.75F);
  payload.insert(payload.end(), {42, 5, 2});

  AppendPod(&payload, std::uint32_t{200});
  AppendPod(&payload, -4.0F);
  AppendPod(&payload, 5.0F);
  AppendPod(&payload, 6.0F);
  payload.insert(payload.end(), {84, 9, 3});

  orbvi_sdk::FrameView frame;
  frame.stream_id = orbvi_sdk::StreamId::LidarPointCloud;
  frame.format = orbvi_sdk::FrameFormat::Mid360Custom;
  frame.timestamp_ns = 1'750'000'000'000'000'000ULL;
  frame.frame_id = "livox_frame";
  frame.payload_data = payload.data();
  frame.payload_size = payload.size();

  const auto result = orbvi_studio::MapPointCloudFrame(frame);

  Expect(result.error.empty(), "valid MID360 payload should map");
  Expect(result.point_cloud.has_value(), "valid MID360 payload should produce a point cloud");
  Expect(
      result.point_cloud->topic == "/orbvi/lidar/points",
      "point cloud topic should be stable");
  Expect(result.point_cloud->timebase_ns == frame.timestamp_ns, "timebase should be preserved");
  Expect(result.point_cloud->lidar_id == 7, "LiDAR id should be preserved");
  Expect(result.point_cloud->points.size() == 2, "point count should be preserved");
  const auto& first = result.point_cloud->points.front();
  Expect(
      first.offset_time == 100 && first.x == 1.25F && first.y == -2.5F &&
          first.z == 3.75F && first.reflectivity == 42 && first.tag == 5 &&
          first.line == 2,
      "all Livox point fields should be preserved");
}

void TestRegisteredCloudUsesSdkDecoderAndPreservesXyziRgb() {
  // OLPC fixture: one SDK registered point with fractional float intensity.
  std::vector<std::uint8_t> payload{
      0x4f, 0x4c, 0x50, 0x43, 1, 0, 20, 0, 1, 0, 0, 0};
  for (const auto value : {1.25F, -2.5F, 3.75F, 512.75F}) AppendPod(&payload, value);
  payload.insert(payload.end(), {17, 63, 211, 0});
  orbvi_sdk::FrameView frame;
  frame.stream_id = orbvi_sdk::StreamId::RegisteredCloud;
  frame.format = orbvi_sdk::FrameFormat::RegisteredPointXyziRgb;
  frame.frame_id = "camera_init";
  frame.timestamp_domain = orbvi_sdk::TimestampDomain::Realtime;
  frame.timestamp_ns = 1'750'000'000'123'456'789ULL;
  frame.payload_data = payload.data();
  frame.payload_size = payload.size();
  const auto mapped = orbvi_studio::MapRegisteredCloudFrame(frame);
  Expect(mapped.error.empty() && mapped.point_cloud.has_value(),
         "valid SDK registered cloud should map");
  const auto& cloud = *mapped.point_cloud;
  Expect(cloud.topic == "/orbvi/lidar/registered/points" &&
             cloud.frame_id == "camera_init" &&
             cloud.timestamp_ns == frame.timestamp_ns &&
             cloud.has_rgb && cloud.has_intensity && cloud.points.size() == 1,
         "registered cloud must preserve its world frame, source time and separate topic");
  const auto& point = cloud.points.front();
  Expect(point.x == 1.25F && point.y == -2.5F && point.z == 3.75F &&
             point.intensity == 512.75F && point.r == 17 && point.g == 63 && point.b == 211,
         "XYZ, floating-point intensity and camera RGB must remain unchanged");

  --frame.payload_size;
  Expect(!orbvi_studio::MapRegisteredCloudFrame(frame).point_cloud.has_value(),
         "SDK decoder must reject truncated registered points");
  ++frame.payload_size;
  frame.frame_id = "lidar_frame";
  Expect(!orbvi_studio::MapRegisteredCloudFrame(frame).point_cloud.has_value(),
         "registered points must not be relabelled as raw LiDAR coordinates");
  frame.frame_id = "camera_init";
  frame.stream_id = orbvi_sdk::StreamId::LidarPointCloud;
  Expect(!orbvi_studio::MapRegisteredCloudFrame(frame).point_cloud.has_value(),
         "raw LiDAR must not be interpreted as registered RGB");
}

void TestVisualPointCloudPreservesSdkColorsAndFrame() {
  orbvi_sdk::PointCloud cloud;
  cloud.frame_id = "base_link";
  cloud.timestamp_ns = 1'750'000'000'000'000'000ULL;
  cloud.points.push_back({1.0F, 2.0F, 3.0F, 12, 34, 56});
  const auto mapped = orbvi_studio::MapVisualPointCloud(cloud);
  Expect(mapped.error.empty() && mapped.point_cloud.has_value(),
         "SDK visual point cloud should map");
  Expect(mapped.point_cloud->topic == "/orbvi/depth/points" &&
         mapped.point_cloud->has_rgb &&
         mapped.point_cloud->frame_id == cloud.frame_id &&
         mapped.point_cloud->timestamp_ns == cloud.timestamp_ns,
         "visual cloud identity and RGB contract should be preserved");
  Expect(mapped.point_cloud->points.size() == 1 &&
         mapped.point_cloud->points[0].r == 12 &&
         mapped.point_cloud->points[0].g == 34 &&
         mapped.point_cloud->points[0].b == 56,
         "SDK point colors should be preserved");
}

void TestVioPayloadPreservesPoseTwistAndCovariance() {
  std::vector<std::uint8_t> payload;
  for (int index = 1; index <= 85; ++index) {
    AppendDouble(&payload, static_cast<double>(index));
  }
  orbvi_sdk::MetadataMap metadata{
      {"vio_source", "propagated"},
      {"child_frame_id", "base_link"},
      {"localization_source", "omni_livo"},
      {"tracking_state", "DEGRADED"},
      {"tracking_reason", "test"},
      {"twist_frame_id", "map"},
  };
  orbvi_sdk::FrameView frame;
  frame.stream_id = orbvi_sdk::StreamId::OptimizedPose;
  frame.format = orbvi_sdk::FrameFormat::LocalizationPose;
  frame.peer_contract = orbvi_sdk::PeerContract::Current;
  frame.timestamp_ns = 1'750'000'000'000'000'000ULL;
  frame.frame_id = "map";
  frame.metadata = &metadata;
  frame.payload_data = payload.data();
  frame.payload_size = payload.size();

  const auto result = orbvi_studio::MapVioFrame(frame);

  Expect(result.error.empty(), "valid VIO payload should map");
  Expect(result.pose.has_value(), "valid VIO payload should produce a pose");
  Expect(
      result.pose->topic == "/orbvi/vio/optimized/pose",
      "optimized VIO pose topic should be stable");
  Expect(
      result.pose->position_x == 1.0 &&
          result.pose->orientation_w == 7.0,
      "VIO pose should preserve wire order");
  Expect(result.odometry.has_value(), "valid VIO payload should produce full odometry");
  Expect(
      result.odometry->topic == "/orbvi/vio/optimized/odometry",
      "optimized odometry topic should be stable");
  Expect(result.odometry->payload.find("\"localization_source\":\"omni_livo\"") != std::string::npos &&
             result.odometry->payload.find("\"tracking_state\":\"DEGRADED\"") != std::string::npos &&
             result.odometry->payload.find("\"twist_frame_id\":\"map\"") != std::string::npos,
         "source, tracking quality and twist frame should survive mapping");
  Expect(
      result.odometry->payload.find(
          "\"linear\":{\"x\":8,\"y\":9,\"z\":10}") !=
          std::string::npos,
      "linear twist should be preserved");
  Expect(
      result.odometry->payload.find(
          "\"angular\":{\"x\":11,\"y\":12,\"z\":13}") !=
          std::string::npos,
      "angular twist should be preserved");
  Expect(
      result.odometry->payload.find("\"pose_covariance\":[14,15,16") !=
          std::string::npos,
      "pose covariance should be included");
  Expect(
      result.odometry->payload.find("\"twist_covariance\":[50,51,52") !=
          std::string::npos,
      "twist covariance should be included");
  frame.stream_id = orbvi_sdk::StreamId::PredictedPose;
  const auto predicted = orbvi_studio::MapVioFrame(frame);
  Expect(predicted.odometry.has_value() &&
             predicted.odometry->topic == "/orbvi/vio/propagated/odometry",
         "stream id determines predicted topic independently of tracking and old metadata");
  frame.stream_id = orbvi_sdk::StreamId::VioPose;
  Expect(!orbvi_studio::MapVioFrame(frame).error.empty(), "retired mixed live stream is rejected");
}

void TestDisparityMapsToFoxgloveRawImage() {
  orbvi_sdk::MetadataMap metadata{
      {"width", "2"},
      {"height", "2"},
      {"stride", "8"},
      {"encoding", "32FC1"},
  };
  const std::vector<std::uint8_t> payload(16, 0x2a);
  orbvi_sdk::FrameView frame;
  frame.stream_id = orbvi_sdk::StreamId::Disparity;
  frame.format = orbvi_sdk::FrameFormat::Disparity32F;
  frame.timestamp_ns = 123;
  frame.frame_id = "orbvi/disparity";
  frame.metadata = &metadata;
  frame.payload_data = payload.data();
  frame.payload_size = payload.size();

  const auto result = orbvi_studio::MapDisparityFrame(frame);

  Expect(result.error.empty(), "valid disparity should map");
  Expect(result.image.has_value(), "valid disparity should produce an image");
  Expect(
      result.image->topic == "/orbvi/disparity/image",
      "disparity topic should be stable");
  Expect(
      result.image->width == 2 && result.image->height == 2 &&
          result.image->step == 8 && result.image->encoding == "32FC1",
      "disparity geometry and encoding should be preserved");
  Expect(result.image->data == payload, "disparity bytes should pass through");
}

void TestDepthMapMapsToFoxgloveRawImage() {
  const std::vector<std::uint8_t> payload(16, 0x11);
  orbvi_sdk::DepthMapView depth;
  depth.pixel_format = orbvi_sdk::DepthPixelFormat::Float32Meters;
  depth.width = 2;
  depth.height = 2;
  depth.stride = 8;
  depth.timestamp_ns = 456;
  depth.frame_id = "orbvi/depth";
  depth.data = payload.data();
  depth.data_size = payload.size();

  const auto result = orbvi_studio::MapDepthMap(depth);

  Expect(result.error.empty(), "valid depth map should map");
  Expect(result.image.has_value(), "valid depth map should produce an image");
  Expect(
      result.image->topic == "/orbvi/depth/image",
      "depth topic should be stable");
  Expect(
      result.image->encoding == "32FC1" && result.image->data == payload,
      "depth format and bytes should be preserved");
}

void CheckScalarAtlasLayout(const char* layout, std::uint32_t width,
                            std::uint32_t height, const char* encoding,
                            std::uint32_t bytes_per_pixel) {
  orbvi_sdk::MetadataMap metadata{
      {"layout", layout},
      {"disparity_tile_count", "4"},
      {"disparity_tile_width", std::to_string(width)},
      {"disparity_tile_height", std::to_string(height)},
  };
  orbvi_studio::RawImageFrame atlas;
  atlas.topic = "/orbvi/disparity/image";
  atlas.frame_id = "orbvi/disparity";
  atlas.timestamp_ns = 123;
  const auto row_bytes = width * bytes_per_pixel;
  atlas.width = width;
  atlas.height = 4 * height;
  atlas.step = row_bytes + 2;  // Row padding must not leak into a tile.
  atlas.encoding = encoding;
  atlas.data.resize(atlas.step * atlas.height);
  for (std::uint32_t row = 0; row < atlas.height; ++row) {
    std::fill_n(atlas.data.begin() + row * atlas.step, row_bytes,
                static_cast<std::uint8_t>(row / height + 1));
  }
  const auto result = orbvi_studio::SplitScalarImageTiles(atlas, &metadata);
  Expect(result.error.empty() && result.images.size() == 4,
         "SDK scalar atlas should split into four tiles");
  const std::vector<std::string> directions{"front", "right", "rear", "left"};
  for (int index = 0; index < 4; ++index) {
    const auto& tile = result.images[index];
    Expect(tile.topic == "/orbvi/disparity/" + directions[index] + "/image" &&
               tile.width == width && tile.height == height && tile.step == row_bytes &&
               tile.timestamp_ns == 123 && tile.data.size() == row_bytes * height &&
               tile.data.front() == index + 1 && tile.data.back() == index + 1,
           "tile must preserve SDK band order, pixels, and timestamp");
  }
  atlas.topic = "/orbvi/depth/image";
  const auto depth = orbvi_studio::SplitScalarImageTiles(atlas, &metadata);
  Expect(depth.images.size() == 4 && depth.images[0].topic == "/orbvi/depth/front/image",
         "depth atlas should follow the same SDK tile metadata");
  metadata["disparity_tile_height"] = std::to_string(height + 1);
  Expect(!orbvi_studio::SplitScalarImageTiles(atlas, &metadata).error.empty(),
         "mismatched metadata must not be guessed");
  Expect(!orbvi_studio::SplitScalarImageTiles(atlas, nullptr).error.empty(),
         "missing metadata must not be guessed");
}

void TestScalarAtlasSplitsFourDirectionsAndRejectsInvalidLayout() {
  CheckScalarAtlasLayout("vertical_4x_320x256", 320, 256, "32FC1", 4);
  CheckScalarAtlasLayout("vertical_4x_640x480", 640, 480, "16UC1", 2);
  CheckScalarAtlasLayout("vertical_4x_640x480", 640, 480, "32FC1", 4);
}

void TestDepthPanoramaMapsToFoxgloveRawImage() {
  const std::vector<std::uint8_t> payload(2048 * 464 * sizeof(float), 0x22);
  orbvi_sdk::DepthPanorama panorama;
  panorama.width = 2048;
  panorama.height = 464;
  panorama.stride = panorama.width * sizeof(float);
  panorama.timestamp_ns = 789;
  panorama.frame_id = "orbvi/depth/panorama";
  panorama.data = payload;

  orbvi_sdk::DepthMapView view;
  view.pixel_format = panorama.pixel_format;
  view.width = panorama.width;
  view.height = panorama.height;
  view.stride = panorama.stride;
  view.timestamp_ns = panorama.timestamp_ns;
  view.frame_id = panorama.frame_id;
  view.data = panorama.data.data();
  view.data_size = panorama.data.size();
  const auto result =
      orbvi_studio::MapDepthPanorama(view);

  Expect(result.error.empty(), "valid depth panorama should map");
  Expect(
      result.image.has_value(),
      "valid depth panorama should produce an image");
  Expect(
      result.image->topic == "/orbvi/depth/panorama",
      "depth panorama topic should match the legacy bridge");
  Expect(
      result.image->width == 2048 &&
          result.image->height == 464 &&
          result.image->step == 2048 * sizeof(float) &&
          result.image->encoding == "32FC1",
      "depth panorama geometry, unit encoding, and stride should be preserved");
  Expect(
      result.image->data.empty() &&
          result.image->payload_data() == view.data &&
          result.image->payload_size() == payload.size(),
      "depth panorama should borrow callback-owned bytes without another full-frame copy");
}

void TestStreamChannelDefinitionsAreAvailableBeforeFrames() {
  const auto imu = orbvi_studio::DescribeImuChannel(false);
  const auto lidar_imu = orbvi_studio::DescribeImuChannel(true);
  const auto vio =
      orbvi_studio::DescribeVioOdometryChannel("optimized");

  Expect(
      imu.topic == "/orbvi/imu/data" && !imu.schema.empty() &&
          imu.payload.empty(),
      "device IMU channel should be advertisable before its first frame");
  Expect(
      lidar_imu.topic == "/orbvi/lidar/imu" &&
          lidar_imu.schema == imu.schema,
      "LiDAR IMU should use the same schema on its dedicated topic");
  Expect(
      vio.topic == "/orbvi/vio/optimized/odometry" &&
          !vio.schema.empty() && vio.payload.empty(),
      "VIO odometry channel should be advertisable before its first frame");
}

}  // namespace

int main() {
  TestImuPayloadPreservesAllFields();
  TestImuUsesStrictSdkContract();
  TestLidarImuUsesDedicatedTopic();
  TestMid360PayloadMapsEveryPointField();
  TestVisualPointCloudPreservesSdkColorsAndFrame();
  TestRegisteredCloudUsesSdkDecoderAndPreservesXyziRgb();
  TestVioPayloadPreservesPoseTwistAndCovariance();
  TestDisparityMapsToFoxgloveRawImage();
  TestDepthMapMapsToFoxgloveRawImage();
  TestScalarAtlasSplitsFourDirectionsAndRejectsInvalidLayout();
  TestDepthPanoramaMapsToFoxgloveRawImage();
  TestStreamChannelDefinitionsAreAvailableBeforeFrames();
  return 0;
}
