#pragma once

#include <string>

#include "orbvi_studio/ports.hpp"

namespace orbvi_studio {

struct PollResult {
  bool ok = false;
  DeviceSnapshot snapshot;
  std::string error;
  std::string error_code;
};

class BridgeRuntime {
 public:
  BridgeRuntime(OrbviSource& source, FoxgloveSink& sink);

  PollResult PollOnce();

 private:
  OrbviSource& source_;
  FoxgloveSink& sink_;
};

}  // namespace orbvi_studio
