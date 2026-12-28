import { dlopen, FFIType } from "bun:ffi";

declare const self: Worker;

self.onmessage = (ev: MessageEvent) => {
  const { dylibPath, ctxPtr, wordsBuf, payloadBuf } = ev.data as {
    dylibPath: string;
    ctxPtr: number;
    wordsBuf: Uint8Array;
    payloadBuf: Uint8Array;
  };

  const lib = dlopen(dylibPath, {
    zrowui_brt_thread_enter: { args: [], returns: FFIType.void },
    zrowui_brt_thread_leave: { args: [], returns: FFIType.void },
    zrowui_brt_last_trap_code: { args: [], returns: FFIType.i32 },
    zrowui_worker_attach: { args: [FFIType.ptr], returns: FFIType.i32 },
    zrowui_worker_detach: { args: [], returns: FFIType.i32 },
    zrowui_worker_clean_exit: { args: [FFIType.ptr], returns: FFIType.i32 },
    zrowui_submit_async: {
      args: [FFIType.ptr, FFIType.ptr, FFIType.u32, FFIType.ptr, FFIType.u32, FFIType.ptr],
      returns: FFIType.i32,
    },
    zrowui_queue_get_stats: { args: [FFIType.ptr, FFIType.ptr], returns: FFIType.i32 },
  });

  lib.symbols.zrowui_brt_thread_enter();
  try {
    const attachRc = lib.symbols.zrowui_worker_attach(ctxPtr as any);
    if (attachRc !== 0) {
      throw new Error(`worker_attach failed: ${attachRc}`);
    }
    const seqBuf = new Uint8Array(8);
    const wordCount = wordsBuf.byteLength / 4;
    const submitRc = lib.symbols.zrowui_submit_async(
      ctxPtr as any,
      wordsBuf,
      wordCount,
      payloadBuf,
      payloadBuf.byteLength,
      seqBuf,
    );
    if (submitRc !== 0) {
      throw new Error(`submit_async failed: ${submitRc}`);
    }
    const seq = new DataView(seqBuf.buffer).getBigUint64(0, true);

    const statsBuf = new Uint8Array(16);
    const statsRc = lib.symbols.zrowui_queue_get_stats(ctxPtr as any, statsBuf);
    if (statsRc !== 0) {
      throw new Error(`queue_get_stats failed: ${statsRc}`);
    }
    const sv = new DataView(statsBuf.buffer);
    const queued = sv.getUint32(0, true);
    const inflight = sv.getUint32(8, true);

    const cleanRc = lib.symbols.zrowui_worker_clean_exit(ctxPtr as any);
    const detachRc = lib.symbols.zrowui_worker_detach();
    const trap = lib.symbols.zrowui_brt_last_trap_code();
    self.postMessage({ ok: true, seq: seq.toString(), queued, inflight, cleanRc, detachRc, trap });
  } catch (err) {
    self.postMessage({ ok: false, error: String(err) });
  } finally {
    lib.symbols.zrowui_brt_thread_leave();
    lib.close();
  }
};
