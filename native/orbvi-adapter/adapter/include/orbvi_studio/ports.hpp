#pragma once

#include <string>
#include <utility>
#include <vector>

#include "orbvi_studio/model.hpp"

namespace orbvi_studio {

struct SourceReadResult {
  bool ok = false;
  DeviceSnapshot snapshot;
  std::vector<EncodedMessage> telemetry;
  std::string error;
  std::string error_code;

  static SourceReadResult Success(
      DeviceSnapshot value,
      std::vector<EncodedMessage> telemetry_messages = {}) {
    SourceReadResult result;
    result.ok = true;
    result.snapshot = std::move(value);
    result.telemetry = std::move(telemetry_messages);
    return result;
  }

  static SourceReadResult Failure(
      std::string message,
      std::string code = {}) {
    SourceReadResult result;
    result.error = std::move(message);
    result.error_code = std::move(code);
    return result;
  }
};

struct PublishResult {
  bool ok = false;
  std::string error;

  static PublishResult Success() {
    PublishResult result;
    result.ok = true;
    return result;
  }

  static PublishResult Failure(std::string message) {
    PublishResult result;
    result.error = std::move(message);
    return result;
  }
};

class OrbviSource {
 public:
  virtual ~OrbviSource() = default;
  virtual SourceReadResult ReadStatus() = 0;
};

class FoxgloveSink {
 public:
  virtual ~FoxgloveSink() = default;
  virtual PublishResult Publish(const EncodedMessage& message) = 0;
};

}  // namespace orbvi_studio
