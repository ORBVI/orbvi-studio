#include "orbvi_studio/sensor_mapper.hpp"
#include "orbvi_sdk/image.hpp"
#include "orbvi_sdk/livox.hpp"
#include "orbvi_sdk/imu.hpp"
#include "orbvi_sdk/registered_cloud.hpp"

#include <array>
#include <charconv>
#include <cctype>
#include <cmath>
#include <cstddef>
#include <cstring>
#include <iomanip>
#include <sstream>
#include <string>

namespace orbvi_studio {
namespace {

constexpr std::size_t kVioScalarCount = 85;
std::string JsonEscape(const std::string& value) {
  std::ostringstream output;
  for (const unsigned char character : value) {
    switch (character) {
      case '"':
        output << "\\\"";
        break;
      case '\\':
        output << "\\\\";
        break;
      case '\b':
        output << "\\b";
        break;
      case '\f':
        output << "\\f";
        break;
      case '\n':
        output << "\\n";
        break;
      case '\r':
        output << "\\r";
        break;
      case '\t':
        output << "\\t";
        break;
      default:
        if (character < 0x20) {
          output << "\\u"
                 << std::hex << std::setw(4) << std::setfill('0')
                 << static_cast<unsigned int>(character)
                 << std::dec << std::setfill(' ');
        } else {
          output << static_cast<char>(character);
        }
    }
  }
  return output.str();
}

void AppendNumber(std::ostringstream* output, double value) {
  if (!std::isfinite(value)) {
    *output << "null";
    return;
  }
  std::array<char, 64> buffer{};
  const auto encoded =
      std::to_chars(buffer.data(), buffer.data() + buffer.size(), value);
  if (encoded.ec == std::errc{}) {
    output->write(buffer.data(), encoded.ptr - buffer.data());
  } else {
    *output << std::setprecision(17) << value;
  }
}

template <std::size_t Size>
void AppendVector3(
    std::ostringstream* output,
    const std::array<double, Size>& values,
    std::size_t offset) {
  *output << "{\"x\":";
  AppendNumber(output, values[offset]);
  *output << ",\"y\":";
  AppendNumber(output, values[offset + 1]);
  *output << ",\"z\":";
  AppendNumber(output, values[offset + 2]);
  *output << '}';
}

template <std::size_t Size>
void AppendNumberArray(
    std::ostringstream* output,
    const std::array<double, Size>& values,
    std::size_t offset,
    std::size_t count) {
  *output << '[';
  for (std::size_t index = 0; index < count; ++index) {
    if (index != 0) {
      *output << ',';
    }
    AppendNumber(output, values[offset + index]);
  }
  *output << ']';
}

std::string MetadataValue(
    const orbvi_sdk::FrameView& frame,
    const std::string& key,
    std::string fallback = {}) {
  if (frame.metadata == nullptr) {
    return fallback;
  }
  const auto iterator = frame.metadata->find(key);
  return iterator == frame.metadata->end()
             ? std::move(fallback)
             : iterator->second;
}

template <typename T>
bool ParseUnsignedMetadata(
    const orbvi_sdk::FrameView& frame,
    const std::string& key,
    T* output) {
  const auto value = MetadataValue(frame, key);
  if (value.empty() || output == nullptr) {
    return false;
  }
  T parsed = 0;
  const auto result =
      std::from_chars(value.data(), value.data() + value.size(), parsed);
  if (result.ec != std::errc{} ||
      result.ptr != value.data() + value.size()) {
    return false;
  }
  *output = parsed;
  return true;
}

std::string TopicToken(std::string value, std::string fallback) {
  if (value.empty()) {
    return fallback;
  }
  for (auto& character : value) {
    const auto byte = static_cast<unsigned char>(character);
    if (!std::isalnum(byte) && character != '_' && character != '-') {
      character = '_';
    }
  }
  return value;
}

const std::string& ImuSchema() {
  static const std::string schema = R"json({
  "$schema": "https://json-schema.org/draft/2020-12/schema",
  "title": "orbvi.Imu",
  "type": "object",
  "additionalProperties": false,
  "properties": {
    "timestamp": {
      "type": "object",
      "properties": {
        "sec": { "type": "integer", "minimum": 0 },
        "nsec": { "type": "integer", "minimum": 0, "maximum": 999999999 }
      },
      "required": ["sec", "nsec"]
    },
    "frame_id": { "type": "string" },
    "orientation": { "$ref": "#/$defs/quaternion" },
    "angular_velocity": { "$ref": "#/$defs/vector3" },
    "linear_acceleration": { "$ref": "#/$defs/vector3" },
    "orientation_covariance": { "$ref": "#/$defs/covariance" },
    "angular_velocity_covariance": { "$ref": "#/$defs/covariance" },
    "linear_acceleration_covariance": { "$ref": "#/$defs/covariance" }
  },
  "required": [
    "timestamp",
    "frame_id",
    "orientation",
    "angular_velocity",
    "linear_acceleration",
    "orientation_covariance",
    "angular_velocity_covariance",
    "linear_acceleration_covariance"
  ],
  "$defs": {
    "vector3": {
      "type": "object",
      "properties": {
        "x": { "type": ["number", "null"] },
        "y": { "type": ["number", "null"] },
        "z": { "type": ["number", "null"] }
      },
      "required": ["x", "y", "z"]
    },
    "quaternion": {
      "type": "object",
      "properties": {
        "x": { "type": ["number", "null"] },
        "y": { "type": ["number", "null"] },
        "z": { "type": ["number", "null"] },
        "w": { "type": ["number", "null"] }
      },
      "required": ["x", "y", "z", "w"]
    },
    "covariance": {
      "type": "array",
      "items": { "type": ["number", "null"] },
      "minItems": 9,
      "maxItems": 9
    }
  }
})json";
  return schema;
}

const std::string& OdometrySchema() {
  static const std::string schema = R"json({
  "$schema": "https://json-schema.org/draft/2020-12/schema",
  "title": "orbvi.Odometry",
  "type": "object",
  "properties": {
    "timestamp": {
      "type": "object",
      "properties": {
        "sec": { "type": "integer", "minimum": 0 },
        "nsec": { "type": "integer", "minimum": 0, "maximum": 999999999 }
      },
      "required": ["sec", "nsec"]
    },
    "frame_id": { "type": "string" },
    "child_frame_id": { "type": "string" },
    "localization_source": { "type": "string" },
    "tracking_state": { "type": "string" },
    "tracking_reason": { "type": "string" },
    "twist_frame_id": { "type": "string" },
    "pose": {
      "type": "object",
      "properties": {
        "position": { "$ref": "#/$defs/vector3" },
        "orientation": { "$ref": "#/$defs/quaternion" }
      }
    },
    "twist": {
      "type": "object",
      "properties": {
        "linear": { "$ref": "#/$defs/vector3" },
        "angular": { "$ref": "#/$defs/vector3" }
      }
    },
    "pose_covariance": { "$ref": "#/$defs/covariance" },
    "twist_covariance": { "$ref": "#/$defs/covariance" }
  },
  "$defs": {
    "vector3": {
      "type": "object",
      "properties": {
        "x": { "type": ["number", "null"] },
        "y": { "type": ["number", "null"] },
        "z": { "type": ["number", "null"] }
      }
    },
    "quaternion": {
      "type": "object",
      "properties": {
        "x": { "type": ["number", "null"] },
        "y": { "type": ["number", "null"] },
        "z": { "type": ["number", "null"] },
        "w": { "type": ["number", "null"] }
      }
    },
    "covariance": {
      "type": "array",
      "items": { "type": ["number", "null"] },
      "minItems": 36,
      "maxItems": 36
    }
  },
  "required": [
    "timestamp",
    "frame_id",
    "child_frame_id",
    "pose",
    "twist",
    "pose_covariance",
    "twist_covariance"
  ]
})json";
  return schema;
}

}  // namespace

EncodedMessage DescribeImuChannel(bool lidar_imu) {
  EncodedMessage message;
  message.topic = lidar_imu ? "/orbvi/lidar/imu" : "/orbvi/imu/data";
  message.schema_name = "orbvi.Imu";
  message.schema = ImuSchema();
  return message;
}

EncodedMessage DescribeVioOdometryChannel(const std::string& source) {
  EncodedMessage message;
  message.topic =
      "/orbvi/vio/" + TopicToken(source, "unknown") + "/odometry";
  message.schema_name = "orbvi.Odometry";
  message.schema = OdometrySchema();
  return message;
}

SensorMapResult MapImuFrame(const orbvi_sdk::FrameView& frame) {
  const bool is_device_imu =
      frame.stream_id == orbvi_sdk::StreamId::Imu &&
      frame.format == orbvi_sdk::FrameFormat::ImuSample;
  const bool is_lidar_imu =
      frame.stream_id == orbvi_sdk::StreamId::LidarImu &&
      frame.format == orbvi_sdk::FrameFormat::LidarImuSample;
  if (!is_device_imu && !is_lidar_imu) {
    return {{}, "frame is not an ORBVI IMU sample"};
  }
  if (frame.peer_contract != orbvi_sdk::PeerContract::Current) {
    return {{}, "ORBVI STUDIO requires the Current SDK contract"};
  }
  orbvi_sdk::ImuSample sample;
  if (is_device_imu) {
    auto parsed = orbvi_sdk::ParseImuSample(frame);
    if (!parsed.ok()) return {{}, parsed.error().message};
    sample = std::move(parsed.value());
  } else {
    auto parsed = orbvi_sdk::DecodeLivoxImuFrame(frame);
    if (!parsed.ok()) return {{}, parsed.error().message};
    const auto& lidar = parsed.value();
    sample.timestamp_ns = lidar.timestamp_ns;
    sample.frame_id = lidar.frame_id;
    sample.orientation = lidar.sample.orientation;
    sample.angular_velocity = lidar.sample.angular_velocity;
    sample.linear_acceleration = lidar.sample.linear_acceleration;
    sample.orientation_covariance = lidar.sample.orientation_covariance;
    sample.angular_velocity_covariance = lidar.sample.angular_velocity_covariance;
    sample.linear_acceleration_covariance = lidar.sample.linear_acceleration_covariance;
  }

  std::ostringstream payload;
  payload << "{\"timestamp\":{\"sec\":"
          << sample.timestamp_ns / 1'000'000'000ULL
          << ",\"nsec\":" << sample.timestamp_ns % 1'000'000'000ULL
          << "},\"frame_id\":\"" << JsonEscape(sample.frame_id)
          << "\",\"orientation\":{\"x\":";
  AppendNumber(&payload, sample.orientation[0]);
  payload << ",\"y\":";
  AppendNumber(&payload, sample.orientation[1]);
  payload << ",\"z\":";
  AppendNumber(&payload, sample.orientation[2]);
  payload << ",\"w\":";
  AppendNumber(&payload, sample.orientation[3]);
  payload << "},\"angular_velocity\":";
  AppendVector3(&payload, sample.angular_velocity, 0);
  payload << ",\"linear_acceleration\":";
  AppendVector3(&payload, sample.linear_acceleration, 0);
  payload << ",\"orientation_covariance\":";
  AppendNumberArray(&payload, sample.orientation_covariance, 0, 9);
  payload << ",\"angular_velocity_covariance\":";
  AppendNumberArray(&payload, sample.angular_velocity_covariance, 0, 9);
  payload << ",\"linear_acceleration_covariance\":";
  AppendNumberArray(&payload, sample.linear_acceleration_covariance, 0, 9);
  payload << '}';

  auto message = DescribeImuChannel(is_lidar_imu);
  message.payload = payload.str();
  message.timestamp_ns = sample.timestamp_ns;
  return {std::move(message), {}};
}

PointCloudMapResult MapPointCloudFrame(
    const orbvi_sdk::FrameView& frame) {
  if (frame.stream_id != orbvi_sdk::StreamId::LidarPointCloud ||
      frame.format != orbvi_sdk::FrameFormat::Mid360Custom) {
    return {{}, "frame is not an ORBVI MID360 point cloud"};
  }
  // The SDK owns the MID360 wire contract; STUDIO only maps decoded
  // points into its Foxglove publication model.
  const auto decoded = orbvi_sdk::DecodeLivoxPointCloudPayload(
      frame.payload_data, frame.payload_size);
  if (!decoded.ok()) {
    return {{}, decoded.error().message};
  }

  PointCloudFrame point_cloud;
  point_cloud.topic = "/orbvi/lidar/points";
  point_cloud.frame_id = frame.frame_id;
  point_cloud.timestamp_ns = frame.timestamp_ns;
  point_cloud.timebase_ns = decoded.value().timebase_ns;
  point_cloud.lidar_id = decoded.value().lidar_id;
  point_cloud.points.reserve(decoded.value().points.size());
  for (const auto& source : decoded.value().points) {
    LidarPoint point;
    point.offset_time = source.offset_time_ns;
    point.x = source.x;
    point.y = source.y;
    point.z = source.z;
    point.reflectivity = source.reflectivity;
    point.tag = source.tag;
    point.line = source.line;
    point_cloud.points.push_back(point);
  }
  return {std::move(point_cloud), {}};
}

PointCloudMapResult MapRegisteredCloudFrame(const orbvi_sdk::FrameView& frame) {
  const auto decoded = orbvi_sdk::DecodeRegisteredCloud(frame);
  if (!decoded.ok()) {
    return {{}, decoded.error().message};
  }
  PointCloudFrame result;
  result.topic = "/orbvi/lidar/registered/points";
  result.frame_id = frame.frame_id;
  result.timestamp_ns = decoded.value().timestamp_ns;
  result.has_rgb = true;
  result.has_intensity = true;
  result.points.reserve(decoded.value().points.size());
  for (const auto& source : decoded.value().points) {
    LidarPoint point;
    point.x = source.x;
    point.y = source.y;
    point.z = source.z;
    point.intensity = source.intensity;
    point.r = source.red;
    point.g = source.green;
    point.b = source.blue;
    result.points.push_back(point);
  }
  return {std::move(result), {}};
}

PointCloudMapResult MapVisualPointCloud(const orbvi_sdk::PointCloud& cloud) {
  PointCloudFrame result;
  result.topic = "/orbvi/depth/points";
  result.frame_id = cloud.frame_id;
  result.timestamp_ns = cloud.timestamp_ns;
  result.has_rgb = true;
  result.points.reserve(cloud.points.size());
  for (const auto& source : cloud.points) {
    if (!std::isfinite(source.x) || !std::isfinite(source.y) ||
        !std::isfinite(source.z)) {
      continue;
    }
    LidarPoint point;
    point.x = source.x;
    point.y = source.y;
    point.z = source.z;
    point.r = source.r;
    point.g = source.g;
    point.b = source.b;
    result.points.push_back(point);
  }
  return {std::move(result), {}};
}

VioMapResult MapVioFrame(const orbvi_sdk::FrameView& frame) {
  if (!orbvi_sdk::IsPoseStream(frame.stream_id) ||
      frame.format != orbvi_sdk::FrameFormat::LocalizationPose ||
      frame.peer_contract != orbvi_sdk::PeerContract::Current) {
    return {{}, {}, "frame is not an ORBVI VIO sample"};
  }
  if (frame.payload_data == nullptr ||
      frame.payload_size != kVioScalarCount * sizeof(double)) {
    return {{}, {}, "VIO payload must contain 85 float64 values"};
  }

  std::array<double, kVioScalarCount> values{};
  std::memcpy(values.data(), frame.payload_data, frame.payload_size);
  const std::string source = frame.stream_id == orbvi_sdk::StreamId::PredictedPose
      ? "propagated" : "optimized";
  const auto child_frame_id =
      MetadataValue(frame, "child_frame_id", MetadataValue(frame, "source_child_frame_id"));
  const auto topic_prefix = "/orbvi/vio/" + source;

  PoseFrame pose;
  pose.topic = topic_prefix + "/pose";
  pose.frame_id = frame.frame_id;
  pose.timestamp_ns = frame.timestamp_ns;
  pose.position_x = values[0];
  pose.position_y = values[1];
  pose.position_z = values[2];
  pose.orientation_x = values[3];
  pose.orientation_y = values[4];
  pose.orientation_z = values[5];
  pose.orientation_w = values[6];

  std::ostringstream payload;
  payload << "{\"timestamp\":{\"sec\":"
          << frame.timestamp_ns / 1'000'000'000ULL
          << ",\"nsec\":" << frame.timestamp_ns % 1'000'000'000ULL
          << "},\"frame_id\":\"" << JsonEscape(frame.frame_id)
          << "\",\"child_frame_id\":\"" << JsonEscape(child_frame_id)
          << "\",\"localization_source\":\"" << JsonEscape(MetadataValue(frame, "localization_source"))
          << "\",\"tracking_state\":\"" << JsonEscape(MetadataValue(frame, "tracking_state"))
          << "\",\"tracking_reason\":\"" << JsonEscape(MetadataValue(frame, "tracking_reason"))
          << "\",\"twist_frame_id\":\"" << JsonEscape(MetadataValue(frame, "twist_frame_id"))
          << "\",\"pose\":{\"position\":";
  AppendVector3(&payload, values, 0);
  payload << ",\"orientation\":{\"x\":";
  AppendNumber(&payload, values[3]);
  payload << ",\"y\":";
  AppendNumber(&payload, values[4]);
  payload << ",\"z\":";
  AppendNumber(&payload, values[5]);
  payload << ",\"w\":";
  AppendNumber(&payload, values[6]);
  payload << "}},\"twist\":{\"linear\":";
  AppendVector3(&payload, values, 7);
  payload << ",\"angular\":";
  AppendVector3(&payload, values, 10);
  payload << "},\"pose_covariance\":";
  AppendNumberArray(&payload, values, 13, 36);
  payload << ",\"twist_covariance\":";
  AppendNumberArray(&payload, values, 49, 36);
  payload << '}';

  auto odometry = DescribeVioOdometryChannel(source);
  odometry.payload = payload.str();
  odometry.timestamp_ns = frame.timestamp_ns;
  return {std::move(pose), std::move(odometry), {}};
}

RawImageMapResult MapDisparityFrame(
    const orbvi_sdk::FrameView& frame) {
  const bool is_float =
      frame.stream_id == orbvi_sdk::StreamId::Disparity &&
      frame.format == orbvi_sdk::FrameFormat::Disparity32F;
  const bool is_q8 =
      frame.stream_id == orbvi_sdk::StreamId::Disparity &&
      frame.format == orbvi_sdk::FrameFormat::Disparity16UQ8;
  if (!is_float && !is_q8) {
    return {{}, "frame is not an ORBVI disparity image"};
  }

  RawImageFrame image;
  image.topic = "/orbvi/disparity/image";
  image.frame_id = frame.frame_id;
  image.timestamp_ns = frame.timestamp_ns;
  if (!ParseUnsignedMetadata(frame, "width", &image.width) ||
      !ParseUnsignedMetadata(frame, "height", &image.height) ||
      !ParseUnsignedMetadata(frame, "stride", &image.step)) {
    return {{}, "disparity metadata is missing width, height, or stride"};
  }
  image.encoding =
      MetadataValue(frame, "encoding", is_q8 ? "16UC1" : "32FC1");
  const std::size_t bytes_per_pixel = is_q8 ? 2 : 4;
  const auto expected_size =
      static_cast<std::size_t>(image.step) * image.height;
  if (image.width == 0 || image.height == 0 ||
      image.step < static_cast<std::size_t>(image.width) * bytes_per_pixel ||
      frame.payload_data == nullptr ||
      frame.payload_size != expected_size) {
    return {{}, "disparity payload does not match image geometry"};
  }
  image.data.assign(
      frame.payload_data,
      frame.payload_data + frame.payload_size);
  return {std::move(image), {}};
}

ScalarTilesResult SplitScalarImageTiles(
    const RawImageFrame& image, const orbvi_sdk::MetadataMap* metadata) {
  if (metadata == nullptr) {
    return {{}, "scalar atlas layout metadata is missing"};
  }
  const auto read_uint = [metadata](const char* key, std::uint32_t* output) {
    const auto it = metadata->find(key);
    if (it == metadata->end()) return false;
    const auto& text = it->second;
    const auto parsed = std::from_chars(
        text.data(), text.data() + text.size(), *output);
    return parsed.ec == std::errc{} &&
           parsed.ptr == text.data() + text.size();
  };
  std::uint32_t count = 0, width = 0, height = 0;
  const auto layout = metadata->find("layout");
  if (!read_uint("disparity_tile_count", &count) ||
      !read_uint("disparity_tile_width", &width) ||
      !read_uint("disparity_tile_height", &height)) {
    return {{}, "scalar atlas tile metadata is missing or invalid"};
  }
  // SDK 4V/4VL and X5 4V Lite use the same pair order with distinct tile sizes.
  const bool known_layout = layout != metadata->end() &&
      ((layout->second == "vertical_4x_320x256" && width == 320 && height == 256) ||
       (layout->second == "vertical_4x_640x480" && width == 640 && height == 480));
  if (!known_layout ||
      count != 4 || width != image.width || height == 0 ||
      static_cast<std::uint64_t>(height) * count != image.height ||
      (image.encoding != "32FC1" && image.encoding != "16UC1")) {
    return {{}, "scalar atlas layout does not match SDK four-tile geometry"};
  }
  const auto row_bytes = static_cast<std::size_t>(width) *
                         (image.encoding == "32FC1" ? 4 : 2);
  if (image.step < row_bytes ||
      image.payload_size() != static_cast<std::size_t>(image.step) * image.height ||
      image.payload_data() == nullptr) {
    return {{}, "scalar atlas payload does not match image geometry"};
  }
  ScalarTilesResult result;
  for (std::uint32_t index = 0; index < count; ++index) {
    RawImageFrame tile;
    tile.topic = image.topic.substr(0, image.topic.rfind('/')) + "/" +
                 orbvi_sdk::RectifiedPairDirection(index) + "/image";
    tile.frame_id = image.frame_id;
    tile.timestamp_ns = image.timestamp_ns;
    tile.width = width;
    tile.height = height;
    tile.step = static_cast<std::uint32_t>(row_bytes);
    tile.encoding = image.encoding;
    tile.data.resize(row_bytes * height);
    for (std::uint32_t row = 0; row < height; ++row) {
      std::memcpy(tile.data.data() + row * row_bytes,
                  image.payload_data() +
                      (static_cast<std::size_t>(index) * height + row) * image.step,
                  row_bytes);
    }
    result.images.push_back(std::move(tile));
  }
  return result;
}

RawImageMapResult MapDepthMap(const orbvi_sdk::DepthMapView& depth) {
  RawImageFrame image;
  image.topic = "/orbvi/depth/image";
  image.frame_id = depth.frame_id;
  image.timestamp_ns = depth.timestamp_ns;
  image.width = depth.width;
  image.height = depth.height;
  image.step = depth.stride;
  image.encoding =
      depth.pixel_format == orbvi_sdk::DepthPixelFormat::Uint16Millimeters
          ? "16UC1"
          : "32FC1";
  const std::size_t bytes_per_pixel =
      depth.pixel_format == orbvi_sdk::DepthPixelFormat::Uint16Millimeters
          ? 2
          : 4;
  const auto expected_size =
      static_cast<std::size_t>(depth.stride) * depth.height;
  if (depth.width == 0 || depth.height == 0 ||
      depth.stride <
          static_cast<std::size_t>(depth.width) * bytes_per_pixel ||
      depth.data == nullptr || depth.data_size != expected_size) {
    return {{}, "depth payload does not match image geometry"};
  }
  image.data.assign(depth.data, depth.data + depth.data_size);
  return {std::move(image), {}};
}

RawImageMapResult MapDepthPanorama(
    const orbvi_sdk::DepthMapView& panorama) {
  if (panorama.pixel_format !=
      orbvi_sdk::DepthPixelFormat::Float32Meters) {
    return {{}, "depth panorama must use float32 meters"};
  }
  const auto expected_size =
      static_cast<std::size_t>(panorama.stride) *
      panorama.height;
  if (panorama.width == 0 || panorama.height == 0 ||
      panorama.stride <
          static_cast<std::size_t>(panorama.width) *
              sizeof(float) ||
      panorama.data == nullptr ||
      panorama.data_size != expected_size) {
    return {{}, "depth panorama payload does not match image geometry"};
  }

  RawImageFrame image;
  image.topic = "/orbvi/depth/panorama";
  image.frame_id = panorama.frame_id;
  image.timestamp_ns = panorama.timestamp_ns;
  image.width = panorama.width;
  image.height = panorama.height;
  image.step = panorama.stride;
  image.encoding = "32FC1";
  image.borrowed_data = panorama.data;
  image.borrowed_size = panorama.data_size;
  return {std::move(image), {}};
}

}  // namespace orbvi_studio
