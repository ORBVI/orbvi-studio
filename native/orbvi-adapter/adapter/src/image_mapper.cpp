#include "orbvi_studio/image_mapper.hpp"

#include <cstdint>
#include <string>
#include <utility>

#include "orbvi_sdk/image.hpp"
#include "orbvi_sdk/camera.hpp"
#include "orbvi_sdk/raw_atlas_contract.hpp"

namespace orbvi_studio {
namespace {

std::string RectifiedTopic(const orbvi_sdk::RectifiedImageIdentity &identity) {
  return "/orbvi/rectified/" + identity.pair_direction + "/" + identity.side +
         "/image/compressed";
}

std::uint8_t RequestedRectifiedMask(const ImageTopicDemand &topic_requested) {
  if (!topic_requested) {
    return orbvi_sdk::kAllRectifiedImagesMask;
  }
  std::uint8_t mask = 0;
  for (std::size_t index = 0; index < orbvi_sdk::kRectifiedImageCount;
       ++index) {
    const auto identity = orbvi_sdk::RectifiedImageIdentityForIndex(index);
    if (identity.has_value() && topic_requested(RectifiedTopic(*identity))) {
      mask = static_cast<std::uint8_t>(mask | (1U << index));
    }
  }
  return mask;
}

std::string ImageTopic(const orbvi_sdk::CompressedImage &image) {
  if (image.stream_id == orbvi_sdk::StreamId::RectifiedFisheye) {
    return image.rectified_identity.has_value()
               ? RectifiedTopic(*image.rectified_identity)
               : std::string();
  }
  if (image.stream_id == orbvi_sdk::StreamId::PanoDisplay) {
    return "/orbvi/panorama/image/compressed";
  }
  if (image.stream_id == orbvi_sdk::StreamId::BevDisplay) {
    return "/orbvi/bev/image/compressed";
  }
  return {};
}

std::string RawTopic(const orbvi_sdk::FrameView& frame,
                     const orbvi_sdk::CompressedImage& image,
                     ImageIdentityMode mode) {
  if (mode == ImageIdentityMode::UvcDiagnostic) {
    // This mode is explicitly selected by the adapter, never inferred from
    // missing metadata on a normal device session.
    return "/orbvi/raw/camera_" + image.image_id + "/image/compressed";
  }
  auto identity = orbvi_sdk::ResolveCameraImageIdentity(frame, image);
  if (!identity.ok()) return {};
  const auto& value = identity.value();
  const auto name = value.direction
      ? std::string(orbvi_camera_contract::ToString(*value.direction))
      : "port_" + std::to_string(value.physical_camera_id);
  return "/orbvi/raw/" + name + "/image/compressed";
}

orbvi_sdk::Result<orbvi_sdk::CompressedImageSet> ExtractImages(
    const orbvi_sdk::FrameView& frame, const ImageTopicDemand& requested,
    ImageIdentityMode mode) {
  if (frame.stream_id == orbvi_sdk::StreamId::RawFisheye ||
      frame.stream_id == orbvi_sdk::StreamId::RectifiedFisheye) {
    if (mode == ImageIdentityMode::DeviceContract) {
      auto product = orbvi_sdk::ResolveCameraProduct(frame);
      if (!product.ok()) return product.error();
    } else if (frame.format != orbvi_sdk::FrameFormat::RawAtlasMjpeg) {
      return orbvi_sdk::SdkError{orbvi_sdk::SdkErrorCode::MetadataMismatch,
                                "UVC diagnostic input must be Raw Atlas"};
    }
  }
  if (frame.format == orbvi_sdk::FrameFormat::RawAtlasMjpeg) {
    // The SDK owns layout -> physical camera identity and lossless JPEG crop.
    // Build a mask before extraction, so unopened tiles are never materialized.
    const auto layout = frame.metadata ? frame.metadata->find("layout")
                                      : orbvi_sdk::MetadataMap::const_iterator{};
    const bool four_p = frame.metadata && layout != frame.metadata->end() &&
                       layout->second == orbvi_sdk::kFourPRawAtlasLayout;
    std::uint8_t mask = 0;
    for (std::size_t index = 0; index < orbvi_sdk::kRawAtlasTileCount; ++index) {
      orbvi_sdk::CompressedImage identity;
      identity.stream_id = frame.stream_id;
      identity.image_id = std::to_string(four_p ? orbvi_sdk::kFourPRawAtlasCameraIds[index]
                                               : orbvi_sdk::kRawAtlasCameraIds[index]);
      identity.calibration_version = frame.calibration_version;
      identity.calibration_hash = frame.calibration_hash;
      const auto topic = RawTopic(frame, identity, mode);
      if (!topic.empty() && (!requested || requested(topic))) mask |= 1U << index;
    }
    return orbvi_sdk::ExtractRawAtlasCompressedImages(frame, mask);
  }
  orbvi_sdk::CompressedImageRequest request;
  request.rectified_requested_mask = RequestedRectifiedMask(requested);
  return orbvi_sdk::ExtractCompressedImages(frame, request);
}

ImageMapResult MapBoardBev(const orbvi_sdk::FrameView &frame,
                           const ImageTopicDemand &topic_requested) {
  constexpr const char *kBevTopic = "/orbvi/bev/image/compressed";
  if (frame.format != orbvi_sdk::FrameFormat::BevDisplayJpeg ||
      (frame.compression != orbvi_sdk::Compression::Jpeg &&
       frame.compression != orbvi_sdk::Compression::Mjpeg) ||
      frame.timestamp_ns == 0 || frame.payload_data == nullptr ||
      frame.payload_size == 0) {
    return {{}, "SDK BEV compressed image contract mismatch"};
  }
  if (topic_requested && !topic_requested(kBevTopic)) {
    return {};
  }

  CompressedImageFrame image;
  image.topic = kBevTopic;
  image.frame_id = frame.frame_id;
  image.timestamp_ns = frame.timestamp_ns;
  image.borrowed_data = frame.payload_data;
  image.borrowed_size = frame.payload_size;
  ImageMapResult result;
  result.images.push_back(std::move(image));
  return result;
}

} // namespace

ImageMapResult MapCompressedImages(const orbvi_sdk::FrameView &frame,
                                   const ImageTopicDemand &topic_requested,
                                   ImageIdentityMode identity_mode) {
  if (frame.peer_contract != orbvi_sdk::PeerContract::Current) {
    return {{}, "ORBVI STUDIO requires the Current SDK contract"};
  }
  // BEV is already a typed, validated single-image SDK delivery. Keep the
  // Bridge protocol-thin by selecting its fixed topic from StreamId only;
  // do not parse board wire metadata here.
  if (frame.stream_id == orbvi_sdk::StreamId::BevDisplay) {
    return MapBoardBev(frame, topic_requested);
  }

  auto extracted = ExtractImages(frame, topic_requested, identity_mode);
  if (!extracted.ok()) {
    return {{}, extracted.error().message};
  }

  ImageMapResult result;
  result.images.reserve(extracted.value().images.size());
  for (auto &sdk_image : extracted.value().images) {
    const std::string topic = frame.stream_id == orbvi_sdk::StreamId::RawFisheye
        ? RawTopic(frame, sdk_image, identity_mode) : ImageTopic(sdk_image);
    if (topic.empty()) {
      result.images.clear();
      result.error = "SDK compressed image identity is invalid";
      return result;
    }
    if (topic_requested && !topic_requested(topic)) {
      continue;
    }

    CompressedImageFrame image;
    image.topic = topic;
    image.frame_id = sdk_image.frame_id;
    image.timestamp_ns = sdk_image.timestamp_ns;
    if (!sdk_image.owned_jpeg.empty()) {
      image.data = std::move(sdk_image.owned_jpeg);
    } else {
      image.borrowed_data = sdk_image.jpeg_data();
      image.borrowed_size = sdk_image.jpeg_size();
    }
    if (image.payload_data() == nullptr || image.payload_size() == 0) {
      result.images.clear();
      result.error = "SDK compressed image payload is empty";
      return result;
    }
    result.images.push_back(std::move(image));
  }
  return result;
}

} // namespace orbvi_studio
