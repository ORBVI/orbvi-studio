#pragma once

#include <functional>
#include <string>
#include <vector>

#include "orbvi_studio/model.hpp"
#include "orbvi_sdk/frame.hpp"

namespace orbvi_studio {

struct ImageMapResult {
  std::vector<CompressedImageFrame> images;
  std::string error;
};

using ImageTopicDemand = std::function<bool(const std::string &topic)>;

// UVC-only carries no frozen product identity; expose numbered cameras only.
enum class ImageIdentityMode { DeviceContract, UvcDiagnostic };

ImageMapResult
MapCompressedImages(const orbvi_sdk::FrameView &frame,
                    const ImageTopicDemand &topic_requested = {},
                    ImageIdentityMode identity_mode = ImageIdentityMode::DeviceContract);

}  // namespace orbvi_studio
