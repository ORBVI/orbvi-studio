#pragma once

#include <cstdint>
#include <string>

#include "orbvi_studio/model.hpp"

namespace orbvi_studio {

inline constexpr char kBridgeHealthTopic[] = "/orbvi/bridge/health";
inline constexpr char kBridgeHealthSchema[] = "orbvi.BridgeHealth";

struct BridgeHealth {
  std::string instance_id;
  std::string bridge_version;
  std::uint64_t sequence = 0;
  std::uint64_t started_at_ns = 0;
  std::uint64_t timestamp_ns = 0;
  std::uint32_t connected_clients = 0;
  std::string device_state = "connecting";
};

EncodedMessage EncodeBridgeHealth(const BridgeHealth& health);

}  // namespace orbvi_studio
