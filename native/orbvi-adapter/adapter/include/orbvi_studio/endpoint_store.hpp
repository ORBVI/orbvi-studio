#pragma once

#include <cstdint>
#include <string>

#include "orbvi_studio/device_connection.hpp"

namespace orbvi_studio {

struct StoredDeviceEndpoint {
  bool ok = false;
  bool found = false;
  std::string host;
  std::uint16_t port = 18088;
  DeviceEndpoint endpoint;
  std::string error;
};

std::string DefaultDeviceEndpointPath();
StoredDeviceEndpoint LoadDeviceEndpoint(const std::string& path);
bool SaveDeviceEndpoint(
    const std::string& path,
    const std::string& host,
    std::uint16_t port,
    std::string* error);
bool SaveDeviceEndpoint(
    const std::string& path, const DeviceEndpoint& endpoint, std::string* error);
bool ClearDeviceEndpoint(const std::string& path, std::string* error);

}  // namespace orbvi_studio
