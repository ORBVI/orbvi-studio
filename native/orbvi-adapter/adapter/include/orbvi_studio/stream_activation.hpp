#pragma once

#include <string>
#include <string_view>

#include "orbvi_studio/model.hpp"

namespace orbvi_studio {

bool ShouldActivateStream(const StreamSnapshot& stream);
bool ShouldActivateStream(
    const DeviceSnapshot& snapshot,
    const std::string& stream_id);

bool StreamStartRequiresReconnect(std::string_view error);

template <typename Handle>
bool RemoveInactiveSubscription(Handle* handle) {
  if (!handle->has_value() || handle->value().active()) return false;
  handle->value().stop();
  handle->reset();
  return true;
}

}  // namespace orbvi_studio
