// SPDX-FileCopyrightText: Copyright (C) 2023-2026 Bayerische Motoren Werke Aktiengesellschaft (BMW AG)<lichtblick@bmwgroup.com>
// SPDX-License-Identifier: MPL-2.0

import { buildDeviceConnectionCommand, normalizeDeviceConnectionConfig } from "./deviceConnection";

describe("ORBVI device connection", () => {
  it.each([
    "uvc",
    "uvc-vendor-bulk",
  ])("migrates the saved %s selector to Full Bulk", (transport) => {
    // Given
    const saved = { transport, usbVendorId: 0x3652, usbProductId: 0x1056, usbSerial: " LITE-01 " };

    // When
    const command = buildDeviceConnectionCommand(normalizeDeviceConnectionConfig(saved), "connect");

    // Then
    expect(command).toEqual({
      action: "connect",
      request_id: "connect",
      host: "",
      port: 0,
      transport: "bulk",
      usb_vendor_id: 0x3652,
      usb_product_id: 0x1056,
      usb_serial: "LITE-01",
    });
  });

  it("uses only the request ID and action when disconnecting with an empty USB selector", () => {
    // Given
    const config = normalizeDeviceConnectionConfig({ transport: "bulk" });

    // When
    const command = buildDeviceConnectionCommand(config, "disconnect", "disconnect");

    // Then
    expect(command).toEqual({ action: "disconnect", request_id: "disconnect" });
  });

  it("still sends the selected IP and port when connecting over the network", () => {
    // Given
    const config = normalizeDeviceConnectionConfig({
      transport: "network",
      deviceHost: " 192.0.2.4 ",
      devicePort: 18088,
    });

    // When
    const command = buildDeviceConnectionCommand(config, "connect");

    // Then
    expect(command).toEqual({
      action: "connect",
      request_id: "connect",
      transport: "network",
      host: "192.0.2.4",
      port: 18088,
    });
  });
});
