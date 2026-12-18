// SPDX-FileCopyrightText: Copyright (C) 2023-2026 Bayerische Motoren Werke Aktiengesellschaft (BMW AG)<lichtblick@bmwgroup.com>
// SPDX-License-Identifier: MPL-2.0

// This Source Code Form is subject to the terms of the Mozilla Public
// License, v2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at http://mozilla.org/MPL/2.0/

const { version: electronVersion } = require("electron/package.json");
const fs = require("fs");
const path = require("path");

/**
 * @param {{appPath: string}} params
 * @returns {import("electron-builder").Configuration}
 */
function makeElectronBuilderConfig(params) {
  const adapterStage = path.resolve(__dirname, "../../../native/orbvi-adapter/stage");
  const calibrationDir = path.resolve(__dirname, "../../../native/orbvi-calibration");
  // stage/bin may hold FAST contract stubs (scripts/stage_fast_native.py --stub); never ship them by accident.
  const fastNativeManifest = path.join(calibrationDir, "stage", "fast-native.json");
  if (
    fs.existsSync(fastNativeManifest) &&
    JSON.parse(fs.readFileSync(fastNativeManifest, "utf8")).stub === true &&
    process.env.ORBVI_ALLOW_FAST_STUB !== "1"
  ) {
    throw new Error(
      `${fastNativeManifest} marks FAST stub binaries; stage real ones or set ORBVI_ALLOW_FAST_STUB=1`,
    );
  }
  const adapterResources = [
    ...(fs.existsSync(adapterStage)
      ? [
          {
            from: adapterStage,
            to: "orbvi-adapter",
            filter: [
              "bin/orbvi_studio",
              "bin/orbvi_studio.exe",
              "bin/orbvi_studio_demo*",
              "bin/*.dll",
              "lib/**/*",
            ],
          },
        ]
      : []),
    ...(fs.existsSync(calibrationDir)
      ? [
          {
            from: calibrationDir,
            to: "orbvi-calibration",
            filter: [
              // Calibration engine: git submodule ORBVI/hscalib-engine (git submodule update --init).
              "engine/hscalib_core/**/*.py",
              "engine/scripts/**/*.py", // fast_native.py, kalibr_native.py (Kalibr itself is not bundled)
              "engine/config/**/*", // vins/icm42688.yaml, the default IMU noise model
              "engine/LICENSE",
              "studio_calibration/**/*.py",
              "scripts/**/*.py",
              "config/**/*",
              "stage/**/*",
              "README.md",
              "!**/__pycache__/**",
              "!tests/**",
            ],
          },
        ]
      : []),
  ];
  return {
    electronVersion,
    appId: "org.orbvi.studio",
    extraResources: adapterResources,
    npmRebuild: false,
    asar: true,
    files: ["**/*", "!**/node_modules/**"],
    directories: {
      app: params.appPath,
      buildResources: path.join(__dirname, "../resources"),
    },
    artifactName: "${name}-${version}-${os}-${arch}.${ext}",
    afterPack: path.resolve(__dirname, "afterPack.ts"),
    icon: path.join(__dirname, "../resources/icon/icon.icns"),
    protocols: [
      {
        name: "lichtblick",
        schemes: ["lichtblick"],
      },
    ],
    linux: {
      target: [
        {
          target: "deb",
          arch: ["x64", "arm64"],
        },
        {
          target: "tar.gz",
          arch: ["x64", "arm64"],
        },
      ],
      fileAssociations: [
        {
          ext: "bag",
          name: "ROS Bag File",
          mimeType: "application/octet-stream",
        },
        {
          ext: "mcap",
          name: "MCAP File",
          mimeType: "application/octet-stream",
        },
        {
          ext: "foxe",
          name: "Lichtblick Extension",
          mimeType: "application/zip",
        },
      ],
    },
    win: {
      target: [
        {
          target: "nsis",
          arch: ["x64", "arm64"],
        },
      ],
      icon: path.join(__dirname, "../resources/icon/icon.png"),
      fileAssociations: [
        {
          ext: "bag",
          name: "ROS Bag File",
          icon: path.join(__dirname, "../resources/icon/BagIcon.ico"),
        },
        {
          ext: "mcap",
          name: "MCAP File",
          icon: path.join(__dirname, "../resources/icon/McapIcon.ico"),
        },
        {
          ext: "foxe",
          name: "Lichtblick Extension",
          mimeType: "application/zip",
        },
      ],
    },
    mac: {
      target: {
        target: "default",
        arch: ["universal"],
      },
      category: "public.app-category.developer-tools",
      // Staged native tools (orbvi-adapter, orbvi-calibration stage/bin + stage/lib) are
      // single-arch and byte-identical in the x64 and arm64 halves of a universal build;
      // @electron/universal rejects identical Mach-O files unless they match this pattern.
      // The calibration service checks the binary arch and reports station B as not ready on mismatch.
      x64ArchFiles: "Contents/Resources/{orbvi-adapter,orbvi-calibration}/**",
      icon: path.join(__dirname, "../resources/icon/icon.icns"),
      entitlements: path.join(__dirname, "../resources/mac/entitlements.plist"),
      entitlementsInherit: path.join(__dirname, "../resources/mac/entitlements.plist"),
      extraFiles: [
        {
          from: path.join(
            require.resolve("quicklookjs/index.d.ts"),
            "../dist/PreviewExtension.appex",
          ),
          to: "PlugIns/PreviewExtension.appex",
        },
      ],
      extraResources: [
        { from: path.join(__dirname, "../resources/icon/BagIcon.png"), to: "BagIcon.png" },
        { from: path.join(__dirname, "../resources/icon/McapIcon.png"), to: "McapIcon.png" },
        { from: path.join(__dirname, "../resources/icon/FoxeIcon.png"), to: "FoxeIcon.png" },
      ],
      extendInfo: {
        CFBundleDocumentTypes: [
          {
            CFBundleTypeExtensions: ["bag"],
            CFBundleTypeIconFile: "BagIcon",
            CFBundleTypeName: "ROS Bag File",
            CFBundleTypeRole: "Viewer",
            LSHandlerRank: "Default",
            CFBundleTypeIconSystemGenerated: 1,
            LSItemContentTypes: ["org.ros.bag"],
          },
          {
            CFBundleTypeExtensions: ["mcap"],
            CFBundleTypeIconFile: "McapIcon",
            CFBundleTypeName: "MCAP File",
            CFBundleTypeRole: "Viewer",
            LSHandlerRank: "Owner",
            CFBundleTypeIconSystemGenerated: 1,
            LSItemContentTypes: ["dev.mcap.mcap"],
          },
          {
            CFBundleTypeExtensions: ["foxe"],
            CFBundleTypeIconFile: "FoxeIcon",
            CFBundleTypeName: "Lichtblick Extension File",
            CFBundleTypeRole: "Viewer",
            LSHandlerRank: "Owner",
            CFBundleTypeIconSystemGenerated: 1,
            LSItemContentTypes: ["dev.foxglove.extension"],
          },
        ],
        CFBundleURLTypes: [
          {
            CFBundleURLSchemes: ["foxglove"],
            CFBundleTypeRole: "Viewer",
          },
        ],
        UTExportedTypeDeclarations: [
          {
            UTTypeConformsTo: ["public.data", "public.log", "public.composite-content"],
            UTTypeDescription: "MCAP File",
            UTTypeIcons: { UTTypeIconText: "mcap" },
            UTTypeIdentifier: "dev.mcap.mcap",
            UTTypeTagSpecification: { "public.filename-extension": "mcap" },
            UTTypeReferenceURL: "https://mcap.dev/",
          },
          {
            UTTypeConformsTo: ["public.data", "public.archive", "public.zip-archive"],
            UTTypeDescription: "Lichtblick Extension File",
            UTTypeIcons: { UTTypeIconText: "foxe" },
            UTTypeIdentifier: "dev.foxglove.extension",
            UTTypeTagSpecification: { "public.filename-extension": "foxe" },
            UTTypeReferenceURL: "https://foxglove.dev/docs/studio/extensions/getting-started",
          },
        ],
        UTImportedTypeDeclarations: [
          {
            UTTypeConformsTo: ["public.data", "public.log", "public.composite-content"],
            UTTypeDescription: "ROS 1 Bag File",
            UTTypeIcons: { UTTypeIconText: "bag" },
            UTTypeIdentifier: "org.ros.bag",
            UTTypeTagSpecification: { "public.filename-extension": "bag" },
            UTTypeReferenceURL: "http://wiki.ros.org/Bags",
          },
        ],
      },
    },
    appx: {
      applicationId: "LichtblickSuite",
      backgroundColor: "#f7def6",
      displayName: "Lichtblick",
      identityName: "Lichtblick.Suite",
      publisher: "CN=Lichtblick, O=Lichtblick, L=San Francisco, S=California, C=US",
      publisherDisplayName: "Lichtblick",
      languages: ["en-US"],
      addAutoLaunchExtension: false,
      showNameOnTiles: false,
      setBuildNumber: false,
    },
    dmg: {
      background: path.join(__dirname, "../resources/dmg-background/background.png"),
      contents: [
        { x: 144, y: 170, type: "file" },
        { x: 390, y: 170, type: "link", path: "/Applications" },
      ],
    },
    deb: {
      depends: [
        "libgtk-3-0",
        "libnotify4",
        "libnss3",
        "libxtst6",
        "xdg-utils",
        "libatspi2.0-0",
        "libdrm2",
        "libgbm1",
        "libxcb-dri3-0",
      ],
      afterInstall: path.join(__dirname, "../resources/linux/deb/postinst"),
    },
    snap: {
      confinement: "strict",
      grade: "stable",
      summary: "Integrated visualization and diagnosis tool for robotics",
    },
  };
}

module.exports = { makeElectronBuilderConfig };
