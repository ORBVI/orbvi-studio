#include <atomic>
#include <csignal>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <limits>
#include <string>

#include "orbvi_studio/live_bridge.hpp"

namespace {

std::atomic_bool g_stop{false};

void PrintUsage(const char* program) {
  std::cout
      << "Usage: " << program << " [options]\n"
      << "  --device-host <address>    ORBVI device address (default 127.0.0.1)\n"
      << "  --device-port <port>       ORBVI control port (default 18088)\n"
      << "  --foxglove-host <address>  WebSocket bind address (default 127.0.0.1)\n"
      << "  --foxglove-port <port>     WebSocket port (default 8765)\n"
      << "  --connect-timeout-ms <ms>  SDK connect timeout (default 2000)\n"
      << "  --read-timeout-ms <ms>     SDK read timeout (default 2000)\n"
      << "  --interval-ms <ms>         Status polling interval (default 1000)\n"
      << "  --sdk-receive-queue-depth <count>\n"
      << "                             SDK receive queue depth, 1..32 (default 8)\n"
      << "  --image-pacing-latency-ms <ms>\n"
      << "                             Pace image delivery by SDK timestamps; disabled by default\n"
      << "  --image-pacing-queue-depth <count>\n"
      << "                             Bounded display queue depth (default 8)\n"
      << "  --endpoint-config <path>   Persist the last device endpoint\n"
      << "  --no-endpoint-persistence  Disable endpoint persistence\n"
      << "  --allow-remote             Allow a non-loopback WebSocket bind\n"
      << "  --status-only              Do not subscribe data streams\n"
      << "  --once                     Poll once and exit\n"
      << "  --version                  Print bridge version and exit\n"
      << "  --help                     Show this help\n";
}

bool ParseUnsigned(
    const std::string& text,
    std::uint64_t maximum,
    std::uint64_t* value) {
  if (value == nullptr || text.empty()) {
    return false;
  }
  char* end = nullptr;
  const auto parsed = std::strtoull(text.c_str(), &end, 10);
  if (end == text.c_str() || *end != '\0' || parsed > maximum) {
    return false;
  }
  *value = parsed;
  return true;
}

bool ParseOptions(
    int argc,
    char** argv,
    orbvi_studio::LiveBridgeOptions* options) {
  for (int index = 1; index < argc; ++index) {
    const std::string argument = argv[index];
    if (argument == "--help") {
      PrintUsage(argv[0]);
      return false;
    }
    if (argument == "--once") {
      options->once = true;
      continue;
    }
    if (argument == "--status-only") {
      options->status_only = true;
      continue;
    }
    if (argument == "--allow-remote") {
      options->allow_remote_foxglove_clients = true;
      continue;
    }
    if (argument == "--no-endpoint-persistence") {
      options->endpoint_config.clear();
      continue;
    }
    if (argument == "--endpoint-config" && index + 1 < argc) {
      options->endpoint_config = argv[++index];
      continue;
    }
    if ((argument == "--device-host" || argument == "--foxglove-host") &&
        index + 1 < argc) {
      auto& host = argument == "--device-host"
                       ? options->device_host
                       : options->foxglove_host;
      host = argv[++index];
      if (argument == "--device-host") {
        options->device_endpoint_explicit = true;
      }
      continue;
    }
    if (index + 1 >= argc) {
      std::cerr << "Missing value for " << argument << '\n';
      return false;
    }

    std::uint64_t parsed = 0;
    const bool is_port =
        argument == "--device-port" || argument == "--foxglove-port";
    const auto maximum =
        argument == "--sdk-receive-queue-depth"
            ? std::uint64_t{32}
            : (is_port
                   ? std::uint64_t{
                         std::numeric_limits<std::uint16_t>::max()}
                   : std::uint64_t{
                         std::numeric_limits<std::uint32_t>::max()});
    if (!ParseUnsigned(argv[++index], maximum, &parsed) ||
        (parsed == 0 && argument != "--image-pacing-latency-ms")) {
      std::cerr << "Invalid value for " << argument << '\n';
      return false;
    }

    if (argument == "--device-port") {
      options->device_port = static_cast<std::uint16_t>(parsed);
      options->device_endpoint_explicit = true;
    } else if (argument == "--foxglove-port") {
      options->foxglove_port = static_cast<std::uint16_t>(parsed);
    } else if (argument == "--connect-timeout-ms") {
      options->connect_timeout_ms = static_cast<std::uint32_t>(parsed);
    } else if (argument == "--read-timeout-ms") {
      options->read_timeout_ms = static_cast<std::uint32_t>(parsed);
    } else if (argument == "--interval-ms") {
      options->interval_ms = static_cast<std::uint32_t>(parsed);
    } else if (argument == "--sdk-receive-queue-depth") {
      options->sdk_receive_queue_depth =
          static_cast<std::size_t>(parsed);
    } else if (argument == "--image-pacing-latency-ms") {
      options->image_pacing_latency_ms =
          static_cast<std::uint32_t>(parsed);
    } else if (argument == "--image-pacing-queue-depth") {
      options->image_pacing_queue_depth =
          static_cast<std::size_t>(parsed);
    } else {
      std::cerr << "Unknown option: " << argument << '\n';
      return false;
    }
  }
  return true;
}

void HandleSignal(int) {
  g_stop = true;
}

}  // namespace

int main(int argc, char** argv) {
  if (argc == 2 && std::string(argv[1]) == "--version") {
    std::cout << ORBVI_STUDIO_VERSION << '\n';
    return 0;
  }

  orbvi_studio::LiveBridgeOptions options;
  if (!ParseOptions(argc, argv, &options)) {
    return argc > 1 && std::string(argv[1]) == "--help" ? 0 : 2;
  }

  std::signal(SIGINT, HandleSignal);
  std::signal(SIGTERM, HandleSignal);

  orbvi_studio::LiveBridge bridge(std::move(options));
  return bridge.Run([]() { return g_stop.load(); });
}
