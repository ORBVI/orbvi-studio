import { BRIDGE_HEALTH_TOPIC, normalizeBridgeHealth } from "./bridgeHealth";
import type { BridgeHealth } from "./bridgeHealth";
import {
  DEVICE_CONNECTION_STATUS_TOPIC,
  normalizeDeviceConnectionStatus,
} from "./deviceConnection";
import type { DeviceConnectionStatus } from "./deviceConnection";
import { RegisteredCloudAccumulator } from "./registeredCloudAccumulator";
import type { AccumulatedCloud } from "./registeredCloudAccumulator";

const CLOUD_TOPIC = "/orbvi/lidar/registered/points";
const STATUS_TOPIC = "/orbvi/device/status";

type SessionMessage = { topic: string; message: unknown };
export type RegisteredCloudSessionResult = {
  frame?: { message: unknown; receivedAtMs: number };
  cloud: AccumulatedCloud;
};

function sameEndpoint(left: DeviceConnectionStatus, right: DeviceConnectionStatus): boolean {
  return (
    left.host === right.host &&
    left.port === right.port &&
    (left.transport ?? "network") === (right.transport ?? "network") &&
    left.usbSerial === right.usbSerial &&
    left.usbVendorId === right.usbVendorId &&
    left.usbProductId === right.usbProductId
  );
}

function deviceSerial(message: unknown): string | undefined {
  if (
    typeof message !== "object" ||
    message == undefined ||
    !("device_sn" in message) ||
    typeof message.device_sn !== "string"
  ) {
    return undefined;
  }
  const serial = message.device_sn.trim();
  return serial.length > 0 ? serial : undefined;
}

/** Maintain a display window inside an observed device session; never infer an SDK algorithm generation. */
export class RegisteredCloudSession {
  readonly #accumulator = new RegisteredCloudAccumulator();
  #connection?: DeviceConnectionStatus;
  #health?: BridgeHealth;
  #serial?: string;
  #frame?: RegisteredCloudSessionResult["frame"];
  #result: RegisteredCloudSessionResult = {
    cloud: this.#accumulator.snapshot(),
  };
  #changed = false;

  update(
    messages: readonly SessionMessage[],
    options: {
      active: boolean;
      didSeek?: boolean;
      receivedAtMs: number;
      retentionNowMs?: number;
    },
  ): RegisteredCloudSessionResult {
    if (!options.active || options.didSeek === true) {
      this.#resetCloud();
    }
    if (options.didSeek === true) {
      // A seek may land after the historical connection events. Do not retain the old playback gate.
      this.#connection = undefined;
      this.#health = undefined;
      this.#serial = undefined;
    }

    // currentFrame contains every new message since the prior Foxglove render, not just one scan.
    // Process boundaries and scans in delivery order so an old session cannot survive a reconnect batch.
    for (const event of messages) {
      if (event.topic === DEVICE_CONNECTION_STATUS_TOPIC) {
        const next = normalizeDeviceConnectionStatus(event.message);
        if (next == undefined) {
          continue;
        }
        const previous = this.#connection;
        if (
          next.state !== "connected" ||
          (previous != undefined &&
            (previous.state !== "connected" ||
              !sameEndpoint(previous, next) ||
              (previous.requestId.length > 0 &&
                next.requestId.length > 0 &&
                previous.requestId !== next.requestId)))
        ) {
          this.#resetCloud();
        }
        this.#connection = next;
      } else if (event.topic === BRIDGE_HEALTH_TOPIC) {
        const next = normalizeBridgeHealth(event.message);
        if (next == undefined) {
          continue;
        }
        if (
          next.deviceState !== "connected" ||
          (this.#health != undefined && this.#health.instanceId !== next.instanceId)
        ) {
          this.#resetCloud();
        }
        this.#health = next;
      } else if (event.topic === STATUS_TOPIC) {
        const next = deviceSerial(event.message);
        if (next != undefined) {
          if (this.#serial != undefined && this.#serial !== next) {
            this.#resetCloud();
          }
          this.#serial = next;
        }
      } else if (
        event.topic === CLOUD_TOPIC &&
        options.active &&
        (this.#connection == undefined || this.#connection.state === "connected") &&
        (this.#health == undefined || this.#health.deviceState === "connected")
      ) {
        this.#accumulator.append(event.message, options.retentionNowMs ?? options.receivedAtMs);
        this.#changed = true;
        this.#frame = {
          message: event.message,
          receivedAtMs: options.receivedAtMs,
        };
      }
    }
    return this.#snapshot();
  }

  /** Advance the arrival-time window even when no new scans arrive. */
  expire(nowMs: number): RegisteredCloudSessionResult {
    if (this.#accumulator.expire(nowMs)) {
      this.#changed = true;
      if (this.#accumulator.snapshot().frameCount === 0) {
        this.#frame = undefined;
      }
    }
    return this.#snapshot();
  }

  /** Clear the user's accumulated map while retaining the current device/session admission state. */
  clear(): RegisteredCloudSessionResult {
    this.#resetCloud();
    return this.#snapshot();
  }

  #resetCloud(): void {
    if (
      this.#changed ||
      this.#result.cloud.frameCount > 0 ||
      // Even after the last scan expires, the accumulator retains its last
      // timestamp for deduplication and its eviction counters. A session
      // reset must discard those before an earlier frame can be replayed.
      this.#result.cloud.evictedFrameCount > 0 ||
      this.#result.cloud.notice != undefined ||
      this.#result.cloud.full
    ) {
      this.#accumulator.clear();
      this.#changed = true;
    }
    this.#frame = undefined;
  }

  #snapshot(): RegisteredCloudSessionResult {
    const cloud = this.#changed ? this.#accumulator.snapshot() : this.#result.cloud;
    this.#changed = false;
    if (cloud !== this.#result.cloud || this.#frame !== this.#result.frame) {
      this.#result = {
        cloud,
        ...(this.#frame == undefined ? {} : { frame: this.#frame }),
      };
    }
    return this.#result;
  }
}
