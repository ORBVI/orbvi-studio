type AnimationFrames = {
  request: (callback: FrameRequestCallback) => number;
  cancel: (handle: number) => void;
};

/** Coalesce redraws, including the final update, without an idle animation loop. */
export function createPointCloudDrawScheduler(
  draw: () => void,
  frames: AnimationFrames,
): {
  request: () => void;
  dispose: () => void;
} {
  const intervalMs = 1000 / 60;
  // Browser timestamps are rounded; this still rejects the intervening 120 Hz frame.
  const roundingAllowanceMs = 0.25;
  let nextDrawAt = -Infinity;
  let scheduled: number | undefined;
  let disposed = false;

  const run: FrameRequestCallback = (timestamp) => {
    scheduled = undefined;
    if (disposed) {
      return;
    }
    if (timestamp + roundingAllowanceMs < nextDrawAt) {
      scheduled = frames.request(run);
      return;
    }
    nextDrawAt = timestamp + intervalMs;
    draw();
  };

  return {
    request: () => {
      if (!disposed) {
        scheduled ??= frames.request(run);
      }
    },
    dispose: () => {
      disposed = true;
      if (scheduled != undefined) {
        frames.cancel(scheduled);
        scheduled = undefined;
      }
    },
  };
}
