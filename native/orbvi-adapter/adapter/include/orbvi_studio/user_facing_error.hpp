#pragma once

#include <string>
#include <string_view>
#include "orbvi_studio/device_connection.hpp"

namespace orbvi_studio {

// Maps SDK error codes onto short Chinese prompts for the connection panel.
// Engineering logs should keep the original English SDK detail.
std::string DescribeControlPlaneError(
    std::string_view error_code,
    std::string_view detail = {},
    DeviceTransport transport = DeviceTransport::Network);

std::string DescribeStreamWarning(
    std::string_view stream_name,
    std::string_view error_code,
    std::string_view detail = {});

}  // namespace orbvi_studio
