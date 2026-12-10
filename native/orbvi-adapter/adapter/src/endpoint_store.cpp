#include "orbvi_studio/endpoint_store.hpp"

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <sstream>
#include <string>
#include <system_error>

#include "orbvi_studio/device_connection.hpp"

namespace orbvi_studio {
namespace {

std::string EnvironmentValue(const char* name) {
  const char* value = std::getenv(name);
  return value == nullptr ? std::string{} : std::string(value);
}

std::string EscapeJson(const std::string& value) {
  std::ostringstream out;
  for (const unsigned char character : value) {
    if (character == '"' || character == '\\') out << '\\';
    if (character < 0x20) {
      out << "\\u" << std::hex << std::setw(4) << std::setfill('0')
          << int(character) << std::dec;
    } else {
      out << char(character);
    }
  }
  return out.str();
}

std::string EndpointJson(const DeviceEndpoint& endpoint) {
  std::ostringstream json;
  json << "{\"request_id\":\"persisted\",\"transport\":\""
       << ToString(endpoint.transport) << "\"";
  if (IsUsbTransport(endpoint.transport)) {
    json << ",\"usb_vendor_id\":" << endpoint.usb_vendor_id
         << ",\"usb_product_id\":" << endpoint.usb_product_id
         << ",\"usb_serial\":\"" << EscapeJson(endpoint.usb_serial)
         << "\"";
  } else {
    json << ",\"host\":\"" << EscapeJson(endpoint.host)
         << "\",\"port\":" << endpoint.port;
  }
  json << "}\n";
  return json.str();
}

void SetError(std::string* error, const std::string& value) {
  if (error != nullptr) {
    *error = value;
  }
}

}  // namespace

std::string DefaultDeviceEndpointPath() {
#if defined(_WIN32)
  const auto local_app_data = EnvironmentValue("LOCALAPPDATA");
  const auto base = local_app_data.empty() ? EnvironmentValue("USERPROFILE")
                                           : local_app_data;
  return base.empty()
             ? "orbvi-studio-endpoint.json"
             : (std::filesystem::path(base) / "ORBVI STUDIO" /
                "endpoint.json")
                   .string();
#elif defined(__APPLE__)
  const auto home = EnvironmentValue("HOME");
  return home.empty()
             ? "orbvi-studio-endpoint.json"
             : (std::filesystem::path(home) / "Library" /
                "Application Support" / "ORBVI STUDIO" / "endpoint.json")
                   .string();
#else
  auto base = EnvironmentValue("XDG_CONFIG_HOME");
  if (base.empty()) {
    const auto home = EnvironmentValue("HOME");
    if (!home.empty()) {
      base = (std::filesystem::path(home) / ".config").string();
    }
  }
  return base.empty()
             ? "orbvi-studio-endpoint.json"
             : (std::filesystem::path(base) / "orbvi-studio" /
                "endpoint.json")
                   .string();
#endif
}

StoredDeviceEndpoint LoadDeviceEndpoint(const std::string& path) {
  StoredDeviceEndpoint result;
  if (path.empty()) {
    result.error = "endpoint path is empty";
    return result;
  }

  std::error_code exists_error;
  if (!std::filesystem::exists(path, exists_error)) {
    if (exists_error) {
      result.error = "cannot inspect endpoint file: " + exists_error.message();
      return result;
    }
    result.ok = true;
    return result;
  }
  result.found = true;

  std::ifstream input(path, std::ios::binary);
  if (!input) {
    result.error = "cannot open endpoint file";
    return result;
  }
  std::ostringstream content;
  content << input.rdbuf();
  const auto payload = content.str();
  if (payload.size() > 4096) {
    result.error = "endpoint file is too large";
    return result;
  }

  const auto parsed = ParseDeviceConnectionCommand(payload);
  if (!parsed.ok) {
    result.error = "invalid endpoint file: " + parsed.error;
    return result;
  }
  result.ok = true;
  result.host = parsed.value.host;
  result.port = parsed.value.port;
  result.endpoint = {parsed.value.host, parsed.value.port, parsed.value.transport,
                     parsed.value.usb_vendor_id, parsed.value.usb_product_id,
                     parsed.value.usb_serial};
  return result;
}

bool SaveDeviceEndpoint(
    const std::string& path,
    const std::string& host,
    std::uint16_t port,
    std::string* error) {
  DeviceEndpoint endpoint;
  endpoint.host = host;
  endpoint.port = port;
  return SaveDeviceEndpoint(path, endpoint, error);
}

bool SaveDeviceEndpoint(
    const std::string& path, const DeviceEndpoint& endpoint, std::string* error) {
  if (path.empty()) {
    SetError(error, "endpoint path is empty");
    return false;
  }
  const auto payload = EndpointJson(endpoint);
  const auto validated = ParseDeviceConnectionCommand(payload);
  if (!validated.ok) {
    SetError(error, validated.error);
    return false;
  }

  const std::filesystem::path target(path);
  std::error_code file_error;
  if (!target.parent_path().empty()) {
    std::filesystem::create_directories(target.parent_path(), file_error);
    if (file_error) {
      SetError(error, "cannot create endpoint directory: " + file_error.message());
      return false;
    }
  }

  auto temporary = target;
  temporary += ".tmp";
  {
    std::ofstream output(temporary, std::ios::binary | std::ios::trunc);
    if (!output || !(output << payload) || !output.flush()) {
      SetError(error, "cannot write endpoint file");
      return false;
    }
  }

  std::filesystem::rename(temporary, target, file_error);
  if (file_error) {
    file_error.clear();
    std::filesystem::remove(target, file_error);
    file_error.clear();
    std::filesystem::rename(temporary, target, file_error);
  }
  if (file_error) {
    SetError(error, "cannot replace endpoint file: " + file_error.message());
    return false;
  }
  SetError(error, "");
  return true;
}

bool ClearDeviceEndpoint(const std::string& path, std::string* error) {
  if (path.empty()) {
    SetError(error, "");
    return true;
  }
  std::error_code file_error;
  std::filesystem::remove(path, file_error);
  if (file_error) {
    SetError(error, "cannot remove endpoint file: " + file_error.message());
    return false;
  }
  SetError(error, "");
  return true;
}

}  // namespace orbvi_studio
