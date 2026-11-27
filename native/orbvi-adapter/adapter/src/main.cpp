#include <atomic>
#include <chrono>
#include <csignal>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <limits>
#include <string>
#include <thread>

#include "orbvi_studio/bridge_health.hpp"
#include "orbvi_studio/bridge_runtime.hpp"
#include "orbvi_studio/demo_source.hpp"
#include "orbvi_studio/foxglove_sink.hpp"

namespace {

struct Options {
  std::string host = "127.0.0.1";
  std::uint16_t port = 8765;
  std::uint32_t interval_ms = 500;
  bool allow_remote = false;
  bool once = false;
};

std::atomic_bool g_stop{false};

std::uint64_t EpochNanoseconds() {
  return static_cast<std::uint64_t>(
      std::chrono::duration_cast<std::chrono::nanoseconds>(
          std::chrono::system_clock::now().time_since_epoch())
          .count());
}

bool IsLoopbackHost(const std::string& host) {
  return host == "127.0.0.1" || host == "localhost" || host == "::1";
}

void PrintUsage(const char* program) {
  std::cout
      << "Usage: " << program << " [options]\n"
      << "  --host <address>       WebSocket bind address (default 127.0.0.1)\n"
      << "  --port <port>          WebSocket port, 0 selects a free port (default 8765)\n"
      << "  --interval-ms <ms>     Status publication interval (default 500)\n"
      << "  --allow-remote         Allow a non-loopback WebSocket bind\n"
      << "  --once                 Publish one snapshot and exit\n"
      << "  --help                 Show this help\n";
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

bool ParseOptions(int argc, char** argv, Options* options) {
  if (options == nullptr) {
    return false;
  }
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
    if (argument == "--allow-remote") {
      options->allow_remote = true;
      continue;
    }
    if (argument == "--host" && index + 1 < argc) {
      options->host = argv[++index];
      continue;
    }
    if ((argument == "--port" || argument == "--interval-ms") &&
        index + 1 < argc) {
      std::uint64_t parsed = 0;
      const std::uint64_t maximum =
          argument == "--port"
              ? std::numeric_limits<std::uint16_t>::max()
              : std::numeric_limits<std::uint32_t>::max();
      if (!ParseUnsigned(argv[++index], maximum, &parsed)) {
        std::cerr << "Invalid value for " << argument << '\n';
        return false;
      }
      if (argument == "--port") {
        options->port = static_cast<std::uint16_t>(parsed);
      } else {
        if (parsed == 0) {
          std::cerr << "--interval-ms must be greater than zero\n";
          return false;
        }
        options->interval_ms = static_cast<std::uint32_t>(parsed);
      }
      continue;
    }
    std::cerr << "Unknown or incomplete option: " << argument << '\n';
    return false;
  }
  return true;
}

void HandleSignal(int) {
  g_stop = true;
}

}  // namespace

int main(int argc, char** argv) {
  Options options;
  if (!ParseOptions(argc, argv, &options)) {
    return argc > 1 && std::string(argv[1]) == "--help" ? 0 : 2;
  }

  std::signal(SIGINT, HandleSignal);
  std::signal(SIGTERM, HandleSignal);

  if (!options.allow_remote && !IsLoopbackHost(options.host)) {
    std::cerr << "Refusing non-loopback Foxglove bind " << options.host
              << " without --allow-remote\n";
    return 1;
  }

  std::string sink_error;
  auto sink = orbvi_studio::FoxgloveSdkSink::Create(
      {options.host, options.port, "ORBVI STUDIO"}, &sink_error);
  if (sink == nullptr) {
    std::cerr << "Failed to start Foxglove WebSocket server: "
              << sink_error << '\n';
    return 1;
  }

  orbvi_studio::DemoSource source;
  orbvi_studio::BridgeRuntime runtime(source, *sink);
  const auto started_at_ns = EpochNanoseconds();
  const auto instance_id = "demo-" + std::to_string(started_at_ns);
  std::uint64_t health_sequence = 0;
  std::cout << "ORBVI STUDIO demo listening on ws://" << options.host << ':'
            << sink->port() << '\n';

  do {
    const auto health_result = sink->PublishBridgeHealth({
        instance_id,
        ORBVI_STUDIO_VERSION,
        health_sequence++,
        started_at_ns,
        EpochNanoseconds(),
        sink->connected_client_count(),
        "connected",
    });
    if (!health_result.ok) {
      std::cerr << "Bridge health publication failed: "
                << health_result.error << '\n';
      return 1;
    }
    const auto result = runtime.PollOnce();
    if (!result.ok) {
      std::cerr << "Bridge publication failed: " << result.error << '\n';
      return 1;
    }
    if (!options.once) {
      std::this_thread::sleep_for(
          std::chrono::milliseconds(options.interval_ms));
    }
  } while (!options.once && !g_stop);

  return 0;
}
