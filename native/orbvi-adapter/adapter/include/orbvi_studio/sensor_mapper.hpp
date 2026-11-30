#pragma once

#include <optional>
#include <vector>
#include <string>

#include "orbvi_studio/model.hpp"
#include "orbvi_sdk/depth.hpp"
#include "orbvi_sdk/frame.hpp"

namespace orbvi_studio {

struct SensorMapResult {
  std::optional<EncodedMessage> message;
  std::string error;
};

struct PointCloudMapResult {
  std::optional<PointCloudFrame> point_cloud;
  std::string error;
};

struct VioMapResult {
  std::optional<PoseFrame> pose;
  std::optional<EncodedMessage> odometry;
  std::string error;
};

struct RawImageMapResult {
  std::optional<RawImageFrame> image;
  std::string error;
};

EncodedMessage DescribeImuChannel(bool lidar_imu);
EncodedMessage DescribeVioOdometryChannel(const std::string& source);
SensorMapResult MapImuFrame(const orbvi_sdk::FrameView& frame);
PointCloudMapResult MapPointCloudFrame(const orbvi_sdk::FrameView& frame);
PointCloudMapResult MapRegisteredCloudFrame(const orbvi_sdk::FrameView& frame);
PointCloudMapResult MapVisualPointCloud(const orbvi_sdk::PointCloud& cloud);
VioMapResult MapVioFrame(const orbvi_sdk::FrameView& frame);
RawImageMapResult MapDisparityFrame(const orbvi_sdk::FrameView& frame);
struct ScalarTilesResult {
  std::vector<RawImageFrame> images;
  std::string error;
};

// Splits only the SDK-declared four-band vertical atlas; never guesses a layout.
ScalarTilesResult SplitScalarImageTiles(
    const RawImageFrame& image, const orbvi_sdk::MetadataMap* metadata);

RawImageMapResult MapDepthMap(const orbvi_sdk::DepthMapView& depth);
RawImageMapResult MapDepthPanorama(
    const orbvi_sdk::DepthMapView& panorama);

}  // namespace orbvi_studio
