#pragma once

#include <cstdint>
#include <string>

#include "orbvi_studio/model.hpp"
#include "orbvi_sdk/client.hpp"

namespace orbvi_studio {

EncodedMessage EncodeSdkDeviceInfo(
    const orbvi_sdk::DeviceInfo& info,
    std::uint64_t timestamp_ns);
EncodedMessage EncodeSdkDeviceStatus(
    const orbvi_sdk::DeviceStatus& status,
    std::uint64_t timestamp_ns);
EncodedMessage EncodeSdkTimeStatus(
    const orbvi_sdk::TimeStatus& time,
    std::uint64_t timestamp_ns);
EncodedMessage EncodeSdkCalibration(
    const orbvi_sdk::CalibrationStatus& calibration,
    std::uint64_t timestamp_ns);
EncodedMessage EncodeSdkOtaProgress(
    const orbvi_sdk::OtaProgress& progress,
    std::uint64_t timestamp_ns);
EncodedMessage EncodeSdkOtaLog(
    const std::string& log,
    std::uint64_t timestamp_ns);
EncodedMessage EncodeSdkTelemetryError(
    std::string topic,
    std::string schema_name,
    std::string error,
    std::uint64_t timestamp_ns);

}  // namespace orbvi_studio
