#include "orbvi_studio/stream_activation.hpp"

#include <cctype>
#include <string>

namespace orbvi_studio {
namespace {

std::string Normalize(std::string value) {
  for (auto& character : value) {
    character = static_cast<char>(
        std::tolower(static_cast<unsigned char>(character)));
  }
  return value;
}

}  // namespace

bool ShouldActivateStream(const StreamSnapshot& stream) {
  const auto status = Normalize(stream.status);
  if (status == "ready" || status == "running" || status == "ok" ||
      status == "active" || status == "streaming") {
    return true;
  }

  return status == "blocked" &&
         Normalize(stream.blocked_reason) == "source_not_ready";
}

bool ShouldActivateStream(
    const DeviceSnapshot& snapshot,
    const std::string& stream_id) {
  for (const auto& stream : snapshot.streams) {
    if (stream.stream_id == stream_id) {
      return ShouldActivateStream(stream);
    }
  }
  return false;
}

bool StreamStartRequiresReconnect(std::string_view error) {
  // The SDK currently exposes its latched start outcome through this message.
  return error.find("disconnect before starting another session") != std::string_view::npos;
}

}  // namespace orbvi_studio
