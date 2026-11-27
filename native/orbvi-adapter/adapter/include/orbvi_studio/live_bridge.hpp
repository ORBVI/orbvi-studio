#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>

#include "orbvi_studio/endpoint_store.hpp"

namespace orbvi_studio {

struct LiveBridgeOptions {
  DeviceEndpoint device_endpoint{"127.0.0.1", 18088};
  std::string device_host = "127.0.0.1";
  std::uint16_t device_port = 18088;
  std::string foxglove_host = "127.0.0.1";
  std::uint16_t foxglove_port = 8765;
  std::uint32_t connect_timeout_ms = 2000;
  std::uint32_t read_timeout_ms = 2000;
  std::uint32_t interval_ms = 1000;
  std::size_t sdk_receive_queue_depth = 8;
  std::uint32_t image_pacing_latency_ms = 0;
  std::size_t image_pacing_queue_depth = 8;
  std::string endpoint_config = DefaultDeviceEndpointPath();
  bool device_endpoint_explicit = false;
  bool allow_remote_foxglove_clients = false;
  bool status_only = false;
  bool once = false;
};

class LiveBridge {
 public:
  explicit LiveBridge(LiveBridgeOptions options);

  int Run(const std::function<bool()>& stop_requested);

 private:
  LiveBridgeOptions options_;
};

}  // namespace orbvi_studio
