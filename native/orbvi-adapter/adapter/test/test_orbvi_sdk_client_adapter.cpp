#include "orbvi_studio/orbvi_sdk_client_adapter.hpp"

#include <cstdlib>
#include <iostream>

namespace {
void Expect(bool condition, const char* message) {
  if (!condition) {
    std::cerr << "FAIL: " << message << '\n';
    std::exit(1);
  }
}
}

int main() {
  using namespace orbvi_studio;
  OrbviSdkClientOptions options;
  options.host = "192.168.1.10";
  options.control_port = 19000;
  options.connect_timeout_ms = 1234;
  options.read_timeout_ms = 2345;
  auto network = MakeOrbviSdkClientOptions(options);
  Expect(network.compatibility_mode == orbvi_sdk::CompatibilityMode::Current,
         "only the refactored Current SDK is supported");
  Expect(!network.allow_sample_endpoint_fallback, "no sample fallback");
  Expect(network.device_options.transport_profile == orbvi_sdk::TransportProfile::NetworkNetwork,
         "network must use the explicit network profile");
  Expect(network.host == options.host && network.control_port == options.control_port &&
         network.connect_timeout_ms == 1234 && network.read_timeout_ms == 2345,
         "endpoint and deadlines must survive option mapping");
  options.endpoint.transport = DeviceTransport::Uvc;
  options.endpoint.usb_vendor_id = 0x1234;
  options.endpoint.usb_product_id = 0x5678;
  options.endpoint.usb_serial = "TEST-USB";
  options.endpoint.uvc_product = "4v-lite";
  auto uvc = MakeOrbviSdkClientOptions(options);
  Expect(uvc.device_options.transport_profile == orbvi_sdk::TransportProfile::UvcOnly,
         "UVC-only must never fall back to a network control session");
  Expect(uvc.usb_selector.vendor_id == 0x1234 && uvc.usb_selector.product_id == 0x5678 &&
         uvc.usb_selector.serial_number == "TEST-USB", "exact USB selector retained");
  Expect(uvc.uvc_only_raw_layout == orbvi_sdk::kRawAtlasLayout, "Lite atlas selection");
  options.endpoint.transport = DeviceTransport::UvcVendorBulk;
  const auto mixed = MakeOrbviSdkClientOptions(options);
  Expect(mixed.device_options.transport_profile == orbvi_sdk::TransportProfile::UvcVendorBulk &&
             mixed.host.empty() && mixed.control_port == 0 &&
             mixed.usb_selector.vendor_id == 0x1234 && mixed.usb_selector.product_id == 0x5678 &&
             mixed.usb_selector.serial_number == "TEST-USB",
         "UVC + Bulk uses the SDK hybrid profile and the selected USB device");
  options.endpoint.transport = DeviceTransport::Bulk;
  options.endpoint.uvc_product = "unknown";
  auto bulk = MakeOrbviSdkClientOptions(options);
  Expect(bulk.device_options.transport_profile == orbvi_sdk::TransportProfile::VendorBulkFull &&
             bulk.compatibility_mode == orbvi_sdk::CompatibilityMode::Current &&
             !bulk.allow_sample_endpoint_fallback, "Full Bulk is explicit Current-only with no fallback");
  Expect(bulk.host.empty() && bulk.control_port == 0 &&
             bulk.usb_selector.vendor_id == 0x1234 &&
             bulk.usb_selector.product_id == 0x5678 &&
             bulk.usb_selector.serial_number == "TEST-USB", "Full Bulk uses only exact USB selector");
  auto contract = orbvi_sdk::ResolveDeviceContract(
      R"({"device_model":"orbvi-4v-lite","hardware_profile":"4v-lite","usb_transport_profile":"vendor-bulk-full","supported_streams":["raw_fisheye_stream","rectified_fisheye_stream","pano_display_stream","imu_stream","predicted_pose_stream","optimized_pose_stream","frame_sync_stream","disparity_stream"]})",
      bulk.compatibility_mode, bulk.device_options.transport_profile);
  Expect(contract.ok(), "firmware-declared Full Bulk accepted by SDK");
  for (auto stream : {orbvi_sdk::StreamId::RawFisheye, orbvi_sdk::StreamId::RectifiedFisheye,
                      orbvi_sdk::StreamId::PanoDisplay, orbvi_sdk::StreamId::Imu,
                      orbvi_sdk::StreamId::PredictedPose, orbvi_sdk::StreamId::OptimizedPose,
                      orbvi_sdk::StreamId::FrameSync}) {
    Expect(contract.value().admit(stream).ok(), "Full Bulk required stream admission");
  }
  Expect(!contract.value().admit(orbvi_sdk::StreamId::VioPose).ok(),
         "Current must reject the retired mixed pose stream");
  Expect(!contract.value().admit(orbvi_sdk::StreamId::BevDisplay).ok() &&
             contract.value().admit(orbvi_sdk::StreamId::Disparity).ok(),
         "Full Bulk excludes BEV but allows advertised disparity over small-data Bulk");
  for (const auto* info : {
      R"({"device_model":"orbvi-4v-lite","hardware_profile":"4v-lite"})",
      R"({"device_model":"orbvi-4p","hardware_profile":"4p","usb_transport_profile":"vendor-bulk-full"})",
      R"({"device_model":"orbvi-4v-lite","nested":{"usb_transport_profile":"vendor-bulk-full"}})"}) {
    Expect(!orbvi_sdk::ResolveDeviceContract(info, bulk.compatibility_mode,
               bulk.device_options.transport_profile).ok(),
           "unsupported firmware/product must be rejected, never downgraded");
  }
  options.endpoint.transport = DeviceTransport::Uvc;
  options.endpoint.uvc_product = "4p";
  Expect(MakeOrbviSdkClientOptions(options).uvc_only_raw_layout == orbvi_sdk::kFourPRawAtlasLayout,
         "4P ports must not reuse a directional atlas contract");

  options.endpoint.uvc_product = "4v-lite";
  options.endpoint.usb_serial = "studio-test-missing-uvc-device";
  OrbviSdkClientAdapter missing_uvc(options);
  const auto missing = missing_uvc.Connect();
  Expect(!missing.ok && missing.error_code != orbvi_sdk::SdkErrorCode::Ok,
         "UVC connect must report an SDK error when no selected camera can open");
  Expect(!missing_uvc.GetContract().has_value(),
         "UVC diagnostics must not claim a product contract");
}
