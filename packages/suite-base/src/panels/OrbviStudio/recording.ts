export const RECORDING_COMMAND_TOPIC = "/orbvi/bridge/recording";
export const RECORDING_COMMAND_SCHEMA = "orbvi.RecordingCommand";
export const RECORDING_STATUS_TOPIC = "/orbvi/bridge/recording/status";

export type RecordingStatus = {
  state: "idle" | "recording" | "stopping" | "completed" | "error";
  path: string;
  message: string;
  errorCode: string;
  imageMessages: number;
  imuMessages: number;
  bytesWritten: number;
  active: boolean;
  complete: boolean;
};

export function normalizeRecordingStatus(value: unknown): RecordingStatus | undefined {
  if (typeof value !== "object" || value == undefined || Array.isArray(value)) {
    return undefined;
  }
  const status = value as Record<string, unknown>;
  if (
    !["idle", "recording", "stopping", "completed", "error"].includes(String(status.state)) ||
    typeof status.path !== "string" ||
    typeof status.message !== "string" ||
    typeof status.active !== "boolean" ||
    typeof status.complete !== "boolean"
  ) {
    return undefined;
  }
  return {
    state: status.state as RecordingStatus["state"],
    path: status.path,
    message: status.message,
    errorCode: typeof status.error_code === "string" ? status.error_code : "",
    imageMessages: typeof status.image_messages === "number" ? status.image_messages : 0,
    imuMessages: typeof status.imu_messages === "number" ? status.imu_messages : 0,
    bytesWritten: typeof status.bytes_written === "number" ? status.bytes_written : 0,
    active: status.active,
    complete: status.complete,
  };
}
