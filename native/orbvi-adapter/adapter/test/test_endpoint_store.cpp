#include "orbvi_studio/endpoint_store.hpp"

#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>

namespace {

void Expect(bool condition, const std::string& message) {
  if (!condition) {
    std::cerr << "FAIL: " << message << '\n';
    std::exit(1);
  }
}

}  // namespace

int main() {
  const auto suffix = std::to_string(
      std::chrono::steady_clock::now().time_since_epoch().count());
  const auto directory =
      std::filesystem::temp_directory_path() /
      ("orbvi-studio-endpoint-" + suffix);
  const auto path = directory / "endpoint.json";

  const auto missing = orbvi_studio::LoadDeviceEndpoint(path.string());
  Expect(missing.ok, "a missing endpoint file should not be an error");
  Expect(!missing.found, "a missing endpoint file should be reported as absent");

  std::string error;
  Expect(
      orbvi_studio::SaveDeviceEndpoint(
          path.string(), "192.168.101.127", 18088, &error),
      "a valid endpoint should persist: " + error);
  const auto loaded = orbvi_studio::LoadDeviceEndpoint(path.string());
  Expect(loaded.ok && loaded.found, "the persisted endpoint should load");
  Expect(loaded.host == "192.168.101.127", "the stored host should round-trip");
  Expect(loaded.port == 18088, "the stored port should round-trip");

  orbvi_studio::DeviceEndpoint uvc{"", 0, orbvi_studio::DeviceTransport::Uvc,
                                   0x3652, 0x1056, "SERIAL-001", "4v-lite"};
  Expect(orbvi_studio::SaveDeviceEndpoint(path.string(), uvc, &error),
         "UVC endpoint should persist");
  const auto uvc_loaded = orbvi_studio::LoadDeviceEndpoint(path.string());
  Expect(uvc_loaded.ok && uvc_loaded.endpoint.transport == orbvi_studio::DeviceTransport::Uvc &&
             uvc_loaded.endpoint.usb_vendor_id == 0x3652 &&
             uvc_loaded.endpoint.usb_product_id == 0x1056 &&
             uvc_loaded.endpoint.usb_serial == "SERIAL-001",
         "UVC endpoint must round-trip");

  auto bulk = uvc;
  bulk.transport = orbvi_studio::DeviceTransport::Bulk;
  bulk.uvc_product = "not-a-product";
  Expect(orbvi_studio::SaveDeviceEndpoint(path.string(), bulk, &error),
         "Full Bulk persistence must not need user-declared UVC product");
  const auto bulk_loaded = orbvi_studio::LoadDeviceEndpoint(path.string());
  Expect(bulk_loaded.ok && bulk_loaded.endpoint.transport == bulk.transport &&
             bulk_loaded.endpoint.host.empty() && bulk_loaded.endpoint.port == 0 &&
             bulk_loaded.endpoint.usb_vendor_id == bulk.usb_vendor_id &&
             bulk_loaded.endpoint.usb_product_id == bulk.usb_product_id &&
             bulk_loaded.endpoint.usb_serial == bulk.usb_serial,
         "Full Bulk selector and transport must round-trip");

  Expect(
      !orbvi_studio::SaveDeviceEndpoint(
          path.string(), "http://invalid", 18088, &error),
      "an invalid host should not be persisted");

  {
    std::ofstream invalid(path, std::ios::trunc);
    invalid << "not json\n";
  }
  const auto malformed = orbvi_studio::LoadDeviceEndpoint(path.string());
  Expect(!malformed.ok, "a malformed endpoint file should be rejected");
  Expect(malformed.found, "a malformed endpoint file still exists");

  Expect(
      !orbvi_studio::DefaultDeviceEndpointPath().empty(),
      "the current platform should expose a default endpoint path");

  std::filesystem::remove(path);
  std::filesystem::remove(directory);
  return 0;
}
