#include "orbvi_studio/client_presence.hpp"

namespace orbvi_studio {

void ClientPresence::Connected() {
  count_.fetch_add(1, std::memory_order_relaxed);
}

void ClientPresence::Disconnected() {
  auto count = count_.load(std::memory_order_relaxed);
  while (count > 0 &&
         !count_.compare_exchange_weak(
             count,
             count - 1,
             std::memory_order_relaxed,
             std::memory_order_relaxed)) {
  }
}

std::uint32_t ClientPresence::Count() const {
  return count_.load(std::memory_order_relaxed);
}

}  // namespace orbvi_studio
