#pragma once

#include <cstdint>

#include "orbvi_studio/model.hpp"
#include "orbvi_sdk/client.hpp"

namespace orbvi_studio {

DeviceSnapshot MapOrbviStatus(
    const orbvi_sdk::DeviceInfo& info,
    const orbvi_sdk::DeviceStatus& status,
    const orbvi_sdk::TimeStatus& time,
    std::uint64_t timestamp_ns,
    const orbvi_sdk::DeviceContract* contract = nullptr);

}  // namespace orbvi_studio
