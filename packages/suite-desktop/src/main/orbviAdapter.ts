// SPDX-License-Identifier: MPL-2.0

import { spawn } from "node:child_process";
import { closeSync, existsSync, openSync } from "node:fs";
import { createConnection } from "node:net";
import { join, resolve } from "node:path";

import { app } from "electron";

import Logger from "@lichtblick/log";

const log = Logger.getLogger(__filename);
const HOST = "127.0.0.1";

export function orbviBridgeDeepLink(port: number): string {
  const url = new URL("lichtblick://open");
  url.searchParams.set("ds", "foxglove-websocket");
  url.searchParams.set("ds.url", `ws://${HOST}:${port}`);
  return url.href;
}

export function startOrbviAdapter({ useDemo, port }: { useDemo: boolean; port: number }): void {
  const root = app.isPackaged
    ? join(process.resourcesPath, "orbvi-adapter")
    : resolve(app.getAppPath(), "../../native/orbvi-adapter/stage");
  const basename = useDemo ? "orbvi_studio_demo" : "orbvi_studio";
  const binary = join(root, "bin", basename + (process.platform === "win32" ? ".exe" : ""));
  if (!existsSync(binary)) {
    log.info("ORBVI device service was not bundled. Using an existing local service if available.");
    return;
  }

  // A service installed separately can keep recording across desktop restarts.
  const probe = createConnection({ host: HOST, port });
  probe.setTimeout(1_000);
  probe.once("connect", () => {
    probe.destroy();
  });
  probe.once("timeout", () => {
    probe.destroy();
  });
  probe.once("error", (error: NodeJS.ErrnoException) => {
    if (error.code !== "ECONNREFUSED") {
      log.warn("Could not check the local ORBVI device service", error);
      return;
    }

    const userData = app.getPath("userData");
    const options = useDemo
      ? ["--host", HOST, "--port", String(port)]
      : [
          "--foxglove-host",
          HOST,
          "--foxglove-port",
          String(port),
          "--endpoint-config",
          join(userData, "orbvi-endpoint.json"),
        ];
    try {
      const logfile = openSync(join(userData, "orbvi-adapter.log"), "a");
      try {
        const child = spawn(binary, options, {
          stdio: ["ignore", logfile, logfile],
          windowsHide: true,
        });
        const stop = () => {
          child.kill();
        };
        app.once("before-quit", stop);
        child.once("close", () => {
          app.removeListener("before-quit", stop);
        });
        child.once("error", (failure) => {
          log.error("Could not start the bundled ORBVI device service", failure);
        });
      } finally {
        closeSync(logfile);
      }
    } catch (failure) {
      log.error("Could not open the ORBVI device service log", failure);
    }
  });
}
