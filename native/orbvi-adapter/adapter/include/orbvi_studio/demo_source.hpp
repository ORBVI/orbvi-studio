#pragma once

#include <cstdint>

#include "orbvi_studio/ports.hpp"

namespace orbvi_studio {

class DemoSource final : public OrbviSource {
 public:
  SourceReadResult ReadStatus() override;

 private:
  std::uint64_t tick_ = 0;
};

}  // namespace orbvi_studio
