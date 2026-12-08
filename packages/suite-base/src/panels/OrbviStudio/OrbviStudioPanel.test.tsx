/** @jest-environment jsdom */
// SPDX-FileCopyrightText: Copyright (C) 2023-2026 Bayerische Motoren Werke Aktiengesellschaft (BMW AG)<lichtblick@bmwgroup.com>
// SPDX-License-Identifier: MPL-2.0

import { render, screen, within } from "@testing-library/react";

import { ImageControls } from "./ImageControls";
import { ConnectionConsole, imageTopicsForView } from "./OrbviStudioPanel";
import { defaultDeviceLayout, restoreStudioLayoutState } from "./studioLayout";

describe("ORBVI Studio Full Bulk", () => {
  it("offers one USB connection option alongside the network option", () => {
    // Given
    render(
      <ConnectionConsole
        config={{ deviceHost: "", devicePort: 18088 }}
        bridgeLiveness="online"
        publishAvailable
        onConfigChange={jest.fn()}
        onConnect={jest.fn()}
        onDisconnect={jest.fn()}
      />,
    );

    // When
    const selector = screen.getByRole("combobox", { name: "设备类型" });

    // Then
    expect(
      within(selector)
        .getAllByRole("option")
        .map((option) => option.textContent),
    ).toEqual(["4V · 网口", "4V Lite · USB"]);
  });

  it("retains the Lite multiview when restoring a UVC diagnostic layout", () => {
    // Given
    const saved = { layoutInitialized: true, viewerMode: "uvc" };

    // When
    const { viewerMode, fourVLiteLayout } = restoreStudioLayoutState(saved);

    // Then
    expect({ viewerMode, fourVLiteLayout }).toEqual({
      viewerMode: "lite",
      fourVLiteLayout: defaultDeviceLayout("lite"),
    });
  });

  it("subscribes to the directional raw topics over Full Bulk", () => {
    // Given
    const directions = ["front", "right", "rear", "left"];

    // When
    const topics = imageTopicsForView("raw", "bulk");

    // Then
    expect(topics).toEqual(
      directions.map((direction) => "/orbvi/raw/" + direction + "/image/compressed"),
    );
  });

  it("omits the BEV option from the Full Bulk view selector", () => {
    // Given
    render(
      <ImageControls
        connected
        onBack={jest.fn()}
        view="raw"
        onViewChange={jest.fn()}
        transport="bulk"
      />,
    );

    // When
    const selector = screen.getByRole("combobox", { name: "选择视图类型" });

    // Then
    expect(within(selector).queryByRole("option", { name: "鸟瞰画面" })).toBeNull();
  });
});
