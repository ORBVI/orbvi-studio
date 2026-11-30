#pragma once

#include <atomic>
#include <cstdint>

namespace orbvi_studio {

class ClientPresence {
 public:
  void Connected();
  void Disconnected();
 std::uint32_t Count() const;

 private:
  std::atomic_uint32_t count_{0};
};

}  // namespace orbvi_studio
