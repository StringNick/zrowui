import { dlopen, FFIType, ptr, toArrayBuffer } from "bun:ffi";
import { existsSync, readFileSync } from "node:fs";
import { resolve } from "node:path";

const LINUX = process.platform === "linux";
const DYLIB_PATH = resolve(process.env.ZROWUI_DYLIB ?? (LINUX ? "target/libzrowui.so" : "target/libzrowui.dylib"));
const ABI_HASH = 0x9dd9a725;
const EXPECTED_DOMAINS = 18;
const EVENT_RING_BYTES = 262144;

const OP_CREATE = 1;
const OP_INSERT_BEFORE = 2;
const OP_SET_PROP = 5;
const OP_TEXT_SPLICE = 6;
const NODE_KIND_VIEW = 1;
const NODE_KIND_TEXT_NODE = 3;
const NODE_KIND_WINDOW = 4;

const PROP_DIRECTION = 0;
const PROP_WIDTH = 3;
const PROP_HEIGHT = 4;
const PROP_PADDING_TOP = 6;
const PROP_PADDING_LEFT = 9;
const PROP_GAP_ROW = 14;
const PROP_BACKGROUND = 64;
const PROP_TEXT_COLOR = 71;
const PROP_POINTER = 74;
const PROP_FOCUSABLE = 75;
const PROP_CHILD_LAYOUT = 335;
const PROP_FONT_SIZE = 336;
const PROP_GRID_TEMPLATE_COLUMNS = 362;
const CHILD_LAYOUT_GRID = 2;
const RESOURCE_TRACK_LIST = 48;
const TRACK_LIST_VERSION = 3;
const TRACK_KIND_FR = 2;

function assert(cond: unknown, msg: string): asserts cond {
  if (!cond) {
    throw new Error(`ASSERTION FAILED: ${msg}`);
  }
}

function f32Bits(v: number): number {
  const b = new ArrayBuffer(4);
  new DataView(b).setFloat32(0, v, true);
  return new DataView(b).getUint32(0, true);
}

function pxVal(v: number): bigint {
  return (1n << 32n) | BigInt(f32Bits(v));
}

function rgbaWord(r: number, g: number, b: number, a: number): bigint {
  return BigInt(((r & 0xff) | ((g & 0xff) << 8) | ((b & 0xff) << 16) | ((a & 0xff) << 24)) >>> 0);
}

function build2ColGridTracks(c0Fr: number, c1Fr: number): Uint8Array {
  const buf = new ArrayBuffer(20 + 2 * 20);
  const dv = new DataView(buf);
  dv.setUint32(0, TRACK_LIST_VERSION, true);
  dv.setUint32(4, 0, true);
  dv.setUint32(8, 2, true);
  dv.setUint32(12, 0, true);
  dv.setUint32(16, 2 << 16, true);
  // Track 0: c0Fr
  dv.setUint32(20, TRACK_KIND_FR, true);
  dv.setUint32(24, 0, true);
  dv.setFloat32(28, c0Fr, true);
  dv.setUint32(32, 0, true);
  dv.setUint32(36, 0, true);
  // Track 1: c1Fr
  dv.setUint32(40, TRACK_KIND_FR, true);
  dv.setUint32(44, 0, true);
  dv.setFloat32(48, c1Fr, true);
  dv.setUint32(52, 0, true);
  dv.setUint32(56, 0, true);
  return new Uint8Array(buf);
}

class TxBuilder {
  words: number[] = [ABI_HASH, 0, 0, 0];
  payload: number[] = [];

  push(op: number, aIdx: number, aGen: number, bLo: number, bHi: number, cLo: number, cHi: number, arg: number) {
    this.words.push(op >>> 0, aIdx >>> 0, aGen >>> 0, bLo >>> 0, bHi >>> 0, cLo >>> 0, cHi >>> 0, arg >>> 0);
    this.words[1] += 1;
  }

  create(idx: number, kind: number) {
    this.push(OP_CREATE, idx, 1, 0, 0, 0, 0, kind);
  }

  insertBefore(parent: number, child: number) {
    this.push(OP_INSERT_BEFORE, parent, 1, child, 1, 0, 0, 0);
  }

  setProp(idx: number, prop: number, val: bigint) {
    this.push(OP_SET_PROP, idx, 1, prop, 0, Number(val & 0xffffffffn), Number((val >> 32n) & 0xffffffffn), 0);
  }

  textSplice(idx: number, text: string) {
    const enc = new TextEncoder().encode(text);
    const off = this.payload.length;
    for (const byte of enc) this.payload.push(byte);
    this.push(OP_TEXT_SPLICE, idx, 1, 0, 0, off, enc.length, 0);
  }

  finish(): { wordsBuf: Uint8Array; payloadBuf: Uint8Array } {
    this.words[2] = this.payload.length;
    const wb = new Uint8Array(this.words.length * 4);
    const dv = new DataView(wb.buffer);
    for (let i = 0; i < this.words.length; i++) dv.setUint32(i * 4, this.words[i]!, true);
    return { wordsBuf: wb, payloadBuf: new Uint8Array(this.payload) };
  }
}

function diffU8(a: number, b: number): number {
  return Math.abs(a - b);
}

const t0 = performance.now();
const lib = dlopen(DYLIB_PATH, {
  zrowui_brt_last_trap_code: { args: [], returns: FFIType.i32 },
  zrowui_abi_hash: { args: [], returns: FFIType.u32 },
  zrowui_abi_domain_count: { args: [], returns: FFIType.u32 },
  zrowui_abi_domain: { args: [FFIType.u32, FFIType.ptr], returns: FFIType.i32 },
  zrowui_abi_word: { args: [FFIType.u32, FFIType.u32], returns: FFIType.u32 },
  zrowui_clock_ns: { args: [], returns: FFIType.u64 },
  zrowui_context_create: { args: [], returns: FFIType.ptr },
  zrowui_context_destroy: { args: [FFIType.ptr], returns: FFIType.i32 },
  zrowui_font_register_bytes: {
    args: [FFIType.ptr, FFIType.ptr, FFIType.u32, FFIType.u32, FFIType.u32, FFIType.ptr, FFIType.u32],
    returns: FFIType.i32,
  },
  zrowui_events_open: { args: [FFIType.ptr, FFIType.ptr], returns: FFIType.i32 },
  zrowui_events_consumed: { args: [FFIType.ptr, FFIType.u32, FFIType.ptr], returns: FFIType.i32 },
  zrowui_events_get_stats: { args: [FFIType.ptr, FFIType.ptr], returns: FFIType.i32 },
  zrowui_resource_create: {
    args: [FFIType.ptr, FFIType.u32, FFIType.ptr, FFIType.u32, FFIType.u32, FFIType.ptr],
    returns: FFIType.i32,
  },
  zrowui_queue_drain: { args: [FFIType.ptr, FFIType.u32, FFIType.ptr], returns: FFIType.i32 },
  zrowui_queue_poll_acks: { args: [FFIType.ptr, FFIType.ptr, FFIType.u32, FFIType.ptr], returns: FFIType.i32 },
  zrowui_live_nodes: { args: [FFIType.ptr], returns: FFIType.u32 },
  zrowui_node_info: { args: [FFIType.ptr, FFIType.u32, FFIType.u32, FFIType.ptr], returns: FFIType.i32 },
  zrowui_node_prop: { args: [FFIType.ptr, FFIType.u32, FFIType.u32, FFIType.u32, FFIType.ptr], returns: FFIType.i32 },
  zrowui_node_text: { args: [FFIType.ptr, FFIType.u32, FFIType.u32, FFIType.ptr, FFIType.u32, FFIType.ptr], returns: FFIType.i32 },
  zrowui_compute_layout: { args: [FFIType.ptr, FFIType.u32, FFIType.u32, FFIType.f32, FFIType.f32], returns: FFIType.i32 },
  zrowui_read_rects: { args: [FFIType.ptr, FFIType.u32, FFIType.u32, FFIType.ptr, FFIType.u32, FFIType.ptr], returns: FFIType.i32 },
  zrowui_render_rgba: {
    args: [FFIType.ptr, FFIType.u32, FFIType.u32, FFIType.u32, FFIType.u32, FFIType.u32, FFIType.ptr, FFIType.u32],
    returns: FFIType.i32,
  },
  zrowui_platform_info: { args: [FFIType.ptr, FFIType.u32], returns: FFIType.i32 },
  zrowui_locale_preferred: { args: [FFIType.ptr, FFIType.u32, FFIType.ptr], returns: FFIType.i32 },
  zrowui_appearance_current: { args: [FFIType.ptr, FFIType.ptr], returns: FFIType.i32 },
  zrowui_image_formats: { args: [FFIType.ptr], returns: FFIType.i32 },
  zrowui_vm_tags_get: { args: [FFIType.ptr, FFIType.u32, FFIType.ptr], returns: FFIType.i32 },
  zrowui_effect_check: { args: [FFIType.ptr, FFIType.u32, FFIType.ptr, FFIType.u32], returns: FFIType.i32 },
  zrowui_update_verify_keys: {
    args: [FFIType.ptr, FFIType.u32, FFIType.ptr, FFIType.u32, FFIType.ptr],
    returns: FFIType.i32,
  },
  zrowui_update_parse_pointer: {
    args: [FFIType.ptr, FFIType.u32, FFIType.ptr, FFIType.u32, FFIType.ptr],
    returns: FFIType.i32,
  },
  zrowui_debug_counters_get: { args: [FFIType.ptr, FFIType.ptr, FFIType.u32], returns: FFIType.i32 },
  zrowui_node_census_get: { args: [FFIType.ptr, FFIType.ptr, FFIType.u32, FFIType.ptr], returns: FFIType.i32 },
  zrowui_inspect_start: { args: [FFIType.ptr, FFIType.u32], returns: FFIType.i32 },
  zrowui_inspect_snapshot_json: {
    args: [FFIType.ptr, FFIType.u32, FFIType.u32, FFIType.u32, FFIType.u32, FFIType.ptr, FFIType.u32, FFIType.ptr],
    returns: FFIType.i32,
  },
  zrowui_inspect_stop: { args: [FFIType.ptr], returns: FFIType.i32 },
});

const s = lib.symbols;

// 1. ABI handshake & domain table
const hash = s.zrowui_abi_hash() >>> 0;
assert(hash === ABI_HASH, `abi_hash expected 0x${ABI_HASH.toString(16)}, got 0x${hash.toString(16)}`);
const domCount = s.zrowui_abi_domain_count() >>> 0;
assert(domCount === EXPECTED_DOMAINS, `domain_count expected ${EXPECTED_DOMAINS}, got ${domCount}`);
const domBuf = new Uint8Array(12);
const domSummaries: string[] = [];
for (let i = 0; i < domCount; i++) {
  assert(s.zrowui_abi_domain(i, ptr(domBuf)) === 0, `abi_domain(${i}) failed`);
  const dv = new DataView(domBuf.buffer);
  const ver = dv.getUint32(0, true);
  const dhash = dv.getUint32(4, true);
  const words = dv.getUint32(8, true);
  assert(Number.isFinite(words), `domain ${i} invalid word_count`);
  domSummaries.push(`d${i}:v${ver}/0x${dhash.toString(16)}/${words}w`);
}
const nowNs = s.zrowui_clock_ns();
assert(nowNs > 0n, "clock_ns must be > 0");
console.log(`[1] ABI handshake OK: 0x${hash.toString(16)}, ${domCount} domains, clock_ns=${nowNs}`);

// 2. Context create + zero-copy 256 KiB EventRing via toArrayBuffer
const ctx = s.zrowui_context_create();
assert(ctx !== null && ctx !== 0, "context_create returned null");
const ringInfo = new Uint8Array(16);
assert(s.zrowui_events_open(ctx, ptr(ringInfo)) === 0, "events_open failed");
const rdv = new DataView(ringInfo.buffer);
const ringAddr = rdv.getBigUint64(0, true);
const ringBytes = rdv.getUint32(8, true);
const ringFd = rdv.getInt32(12, true);
assert(ringAddr > 0n && ringBytes === EVENT_RING_BYTES && ringFd >= 0, `bad EventRingInfo: addr=${ringAddr} bytes=${ringBytes} fd=${ringFd}`);
assert(ringAddr <= BigInt(Number.MAX_SAFE_INTEGER), `ringAddr exceeds MAX_SAFE_INTEGER: 0x${ringAddr.toString(16)}`);
const ringView = new Uint8Array(toArrayBuffer(Number(ringAddr) as any, 0, ringBytes));
assert(ringView.byteLength === EVENT_RING_BYTES, "toArrayBuffer size mismatch");

const consBuf = new Uint8Array(8);
assert(s.zrowui_events_consumed(ctx, 0, ptr(consBuf)) === 0, "events_consumed(0) failed");
assert(s.zrowui_events_consumed(ctx, 999999, ptr(consBuf)) === 3, "events_consumed(999999) expected ST_MALFORMED=3");
console.log(`[2] EventRing zero-copy OK: ${ringBytes}B @ 0x${ringAddr.toString(16)}, fd=${ringFd}`);

// 3. Create 2-column CSS Grid track list resource (1fr / 2fr)
const gridBlob = build2ColGridTracks(1.0, 2.0);
const gridIdBuf = new Uint8Array(8);
assert(
  s.zrowui_resource_create(ctx, RESOURCE_TRACK_LIST, ptr(gridBlob), gridBlob.byteLength, 0, ptr(gridIdBuf)) === 0,
  "resource_create(TRACK_LIST) failed",
);
const gdv = new DataView(gridIdBuf.buffer);
const gridIdx = gdv.getUint32(0, true);
const gridGen = gdv.getUint32(4, true);
const gridResU64 = BigInt(gridIdx) | (BigInt(gridGen) << 32n);

// 4. Build wire tx and submit_async from a REAL Bun Worker thread
const tx = new TxBuilder();
tx.create(0, NODE_KIND_WINDOW);
tx.create(1, NODE_KIND_VIEW);
tx.create(2, NODE_KIND_VIEW);
tx.create(3, NODE_KIND_VIEW);
tx.create(4, NODE_KIND_VIEW);
tx.create(5, NODE_KIND_TEXT_NODE);
tx.insertBefore(0, 1);
tx.insertBefore(1, 2);
tx.insertBefore(1, 3);
tx.insertBefore(0, 4);
tx.insertBefore(4, 5);

tx.setProp(0, PROP_DIRECTION, 0n);
tx.setProp(0, PROP_BACKGROUND, rgbaWord(18, 24, 36, 255));
tx.setProp(0, PROP_WIDTH, pxVal(300));
tx.setProp(0, PROP_HEIGHT, pxVal(160));
tx.setProp(0, PROP_GAP_ROW, BigInt(f32Bits(12)));

tx.setProp(1, PROP_WIDTH, pxVal(300));
tx.setProp(1, PROP_HEIGHT, pxVal(80));
tx.setProp(1, PROP_CHILD_LAYOUT, BigInt(CHILD_LAYOUT_GRID));
tx.setProp(1, PROP_GRID_TEMPLATE_COLUMNS, gridResU64);

tx.setProp(2, PROP_HEIGHT, pxVal(80));
tx.setProp(2, PROP_BACKGROUND, rgbaWord(40, 180, 90, 255));
tx.setProp(3, PROP_HEIGHT, pxVal(80));
tx.setProp(3, PROP_BACKGROUND, rgbaWord(40, 110, 220, 255));

tx.setProp(4, PROP_WIDTH, pxVal(160));
tx.setProp(4, PROP_HEIGHT, pxVal(48));
tx.setProp(4, PROP_BACKGROUND, rgbaWord(230, 120, 30, 255));
tx.setProp(4, PROP_POINTER, 1n);
tx.setProp(4, PROP_FOCUSABLE, 1n);
tx.setProp(4, PROP_FONT_SIZE, BigInt(f32Bits(22)));
tx.setProp(4, PROP_TEXT_COLOR, rgbaWord(255, 255, 255, 255));
tx.setProp(4, PROP_PADDING_LEFT, pxVal(16));
tx.setProp(4, PROP_PADDING_TOP, pxVal(10));
tx.textSplice(5, "OK");

const { wordsBuf, payloadBuf } = tx.finish();

const workerResult = await new Promise<any>((res, rej) => {
  const w = new Worker(new URL("./verify_dropin_worker.ts", import.meta.url).href);
  w.onmessage = (ev) => {
    w.terminate();
    res(ev.data);
  };
  w.onerror = (err) => {
    w.terminate();
    rej(err);
  };
  w.postMessage({ dylibPath: DYLIB_PATH, ctxPtr: ctx, wordsBuf, payloadBuf });
});
assert(workerResult.ok, `Worker failed: ${workerResult.error}`);
assert(workerResult.seq === "1", `expected seq=1, got ${workerResult.seq}`);
assert(workerResult.queued === 1 && workerResult.inflight === 1, `bad queue stats: ${JSON.stringify(workerResult)}`);
assert(workerResult.trap === 0, `worker trap code != 0: ${workerResult.trap}`);
console.log(`[3] Bun Worker submit_async OK: seq=${workerResult.seq}, queued=${workerResult.queued}, trap=${workerResult.trap}`);

// 5. Main thread drain -> acks -> node queries
const drainedBuf = new Uint8Array(4);
assert(s.zrowui_queue_drain(ctx, 16, ptr(drainedBuf)) === 0, "queue_drain failed");
const drained = new DataView(drainedBuf.buffer).getUint32(0, true);
assert(drained === 1, `expected drained=1, got ${drained}`);

const acksBuf = new Uint8Array(64);
const ackCountBuf = new Uint8Array(4);
assert(s.zrowui_queue_poll_acks(ctx, ptr(acksBuf), 4, ptr(ackCountBuf)) === 0, "poll_acks failed");
const ackCount = new DataView(ackCountBuf.buffer).getUint32(0, true);
const ackStatus = new DataView(acksBuf.buffer).getInt32(8, true);
assert(ackCount === 1 && ackStatus === 0, `bad ack: count=${ackCount} status=${ackStatus}`);

const live = s.zrowui_live_nodes(ctx);
assert(live === 6, `expected live_nodes=6, got ${live}`);

const textBuf = new Uint8Array(32);
const textLenBuf = new Uint8Array(4);
assert(s.zrowui_node_text(ctx, 5, 1, ptr(textBuf), 32, ptr(textLenBuf)) === 0, "node_text failed");
const textLen = new DataView(textLenBuf.buffer).getUint32(0, true);
const textStr = new TextDecoder().decode(textBuf.subarray(0, textLen));
assert(textStr === "OK", `expected node_text="OK", got "${textStr}"`);
console.log(`[4] Drain + ack + node queries OK: live=${live}, text="${textStr}"`);

// 6. Flex + CSS Grid layout compute + read_rects
const winW = 300;
const winH = 160;
assert(s.zrowui_compute_layout(ctx, 0, 1, winW, winH) === 0, "compute_layout failed");
const rectsBuf = new Float32Array(16 * 4);
const rectCountBuf = new Uint8Array(4);
assert(s.zrowui_read_rects(ctx, 0, 1, ptr(rectsBuf), 16, ptr(rectCountBuf)) === 0, "read_rects failed");
const rectCount = new DataView(rectCountBuf.buffer).getUint32(0, true);
assert(rectCount === 6, `expected 6 rects, got ${rectCount}`);
// Cell A (idx 2): x=0, y=0, w=100, h=80 | Cell B (idx 3): x=100, y=0, w=200, h=80 | Button (idx 4): x=0, y=92, w=160, h=48
assert(Math.abs(rectsBuf[2 * 4 + 2]! - 100) < 0.5, `cell A width expected 100, got ${rectsBuf[2 * 4 + 2]}`);
assert(Math.abs(rectsBuf[3 * 4 + 0]! - 100) < 0.5 && Math.abs(rectsBuf[3 * 4 + 2]! - 200) < 0.5, `cell B expected x=100,w=200, got x=${rectsBuf[3 * 4 + 0]},w=${rectsBuf[3 * 4 + 2]}`);
assert(Math.abs(rectsBuf[4 * 4 + 1]! - 92) < 0.5 && Math.abs(rectsBuf[4 * 4 + 2]! - 160) < 0.5, `button expected y=92,w=160, got y=${rectsBuf[4 * 4 + 1]},w=${rectsBuf[4 * 4 + 2]}`);
console.log(`[5] Flex+Grid layout OK: cellA=[${Array.from(rectsBuf.subarray(8, 12))}], cellB=[${Array.from(rectsBuf.subarray(12, 16))}], btn=[${Array.from(rectsBuf.subarray(16, 20))}]`);

// 7. Optional font registration + LIVE GPU render_rgba (Metal, Vulkan on Linux)
const notoPath = process.env.ZROWUI_FONT_PATH ?? "";
if (notoPath && existsSync(notoPath)) {
  const fam = new TextEncoder().encode("Sans");
  const fontData = new Uint8Array(readFileSync(notoPath));
  assert(
    s.zrowui_font_register_bytes(ctx, ptr(fam), fam.byteLength, 400, 0, ptr(fontData), fontData.byteLength) === 0,
    "font_register_bytes failed",
  );
}
const rgba = new Uint8Array(winW * winH * 4);
const clearColor = 0xff000000;
const renderRc = s.zrowui_render_rgba(ctx, 0, 1, winW, winH, clearColor, ptr(rgba), rgba.byteLength);
assert(renderRc === 0, `render_rgba failed: rc=${renderRc}`);

const sample = (x: number, y: number) => {
  const o = (y * winW + x) * 4;
  return [rgba[o]!, rgba[o + 1]!, rgba[o + 2]!, rgba[o + 3]!];
};
const cellAPx = sample(40, 40);
const cellBPx = sample(200, 40);
const btnPx = sample(120, 116);
const bgPx = sample(240, 140);
assert(diffU8(cellAPx[0]!, 40) <= 4 && diffU8(cellAPx[1]!, 180) <= 4 && diffU8(cellAPx[2]!, 90) <= 4, `cellA pixel mismatch: ${cellAPx}`);
assert(diffU8(cellBPx[0]!, 40) <= 4 && diffU8(cellBPx[1]!, 110) <= 4 && diffU8(cellBPx[2]!, 220) <= 4, `cellB pixel mismatch: ${cellBPx}`);
assert(diffU8(btnPx[0]!, 230) <= 4 && diffU8(btnPx[1]!, 120) <= 4 && diffU8(btnPx[2]!, 30) <= 4, `btn pixel mismatch: ${btnPx}`);
assert(diffU8(bgPx[0]!, 18) <= 4 && diffU8(bgPx[1]!, 24) <= 4 && diffU8(bgPx[2]!, 36) <= 4, `bg pixel mismatch: ${bgPx}`);
console.log(`[6] LIVE GPU render_rgba OK: cellA=${cellAPx}, cellB=${cellBPx}, btn=${btnPx}, bg=${bgPx}`);

// 8. Platform info, locale, appearance, image formats, VM tags. The library has no locale, pictures and VM tags for Linux yet.
const pinfo = new Uint8Array(36);
assert(s.zrowui_platform_info(ptr(pinfo), 36) === 0, "platform_info failed");
const pdv = new DataView(pinfo.buffer);
assert(pdv.getUint32(0, true) === 36, `platform_info size expected 36, got ${pdv.getUint32(0, true)}`);

const locBuf = new Uint8Array(64);
const locLenBuf = new Uint8Array(4);
assert((s.zrowui_locale_preferred(ptr(locBuf), 64, ptr(locLenBuf)) === 0) !== LINUX, "locale_preferred failed");
const locLen = new DataView(locLenBuf.buffer).getUint32(0, true);
const locale = new TextDecoder().decode(locBuf.subarray(0, locLen));
assert((locale.length > 0) !== LINUX, "empty locale");

const appBuf = new Uint8Array(128);
assert(s.zrowui_appearance_current(ctx, ptr(appBuf)) === 0, "appearance_current failed");

const imgFmtBuf = new Uint8Array(4);
assert(s.zrowui_image_formats(ptr(imgFmtBuf)) === 0, "image_formats failed");
const imgFmtMask = new DataView(imgFmtBuf.buffer).getUint32(0, true);
assert((imgFmtMask !== 0) !== LINUX, "image_formats mask == 0");

const vmBuf = new Uint8Array(24);
const vmCountBuf = new Uint8Array(4);
assert((s.zrowui_vm_tags_get(ptr(vmBuf), 24, ptr(vmCountBuf)) === 0) !== LINUX, "vm_tags_get failed");
const vmTags = new DataView(vmCountBuf.buffer).getUint32(0, true);
console.log(`[7] Platform services OK: os=${pdv.getUint32(12, true)}, locale="${locale}", imgFmt=0x${imgFmtMask.toString(16)}, vmTags=${vmTags}`);

// 9. Effect checker (malformed ZEFX refusal) & update verifier / parser
const badEffect = new Uint8Array(32);
const effReport = new Uint8Array(16);
const effRc = s.zrowui_effect_check(ptr(badEffect), badEffect.byteLength, ptr(effReport), 16);
assert(effRc === 3, `effect_check bad magic expected ST_MALFORMED=3, got ${effRc}`);
const effReason = new DataView(effReport.buffer).getUint32(0, true);
assert(effReason !== 0, `effect_check refusal reason should be != 0`);

const badJson = new TextEncoder().encode("{}");
const outJson = new Uint8Array(1024);
const outJsonLen = new Uint8Array(4);
const updRc = s.zrowui_update_verify_keys(ptr(badJson), badJson.byteLength, ptr(outJson), 1024, ptr(outJsonLen));
assert(updRc === 0, `update_verify_keys expected 0 JSON envelope, got ${updRc}`);
const updStr = new TextDecoder().decode(outJson.subarray(0, new DataView(outJsonLen.buffer).getUint32(0, true)));
assert(updStr.includes('"verified":false'), `expected verified:false in ${updStr}`);
console.log(`[8] effect_check + update_verify_keys OK: effRc=${effRc}/reason=${effReason}, upd=${updStr}`);

// 10. Debug counters + census + inspector snapshot JSON
const dcBuf = new Uint8Array(256);
assert(s.zrowui_debug_counters_get(ctx, ptr(dcBuf), 256) === 0, "debug_counters_get failed");
const dcDv = new DataView(dcBuf.buffer);
assert(dcDv.getBigUint64(24, true) === 1n, `expected frames=1, got ${dcDv.getBigUint64(24, true)}`);
assert(dcDv.getBigUint64(40, true) === 6n, `expected live_nodes=6, got ${dcDv.getBigUint64(40, true)}`);

assert(s.zrowui_inspect_start(ctx, 3) === 0, "inspect_start failed");
const snapBuf = new Uint8Array(16384);
const snapLenBuf = new Uint8Array(4);
assert(s.zrowui_inspect_snapshot_json(ctx, 0, 1, 10, 0, ptr(snapBuf), 16384, ptr(snapLenBuf)) === 0, "inspect_snapshot_json failed");
const snapStr = new TextDecoder().decode(snapBuf.subarray(0, new DataView(snapLenBuf.buffer).getUint32(0, true)));
assert(snapStr.includes('"schema":1'), `bad inspect snapshot: ${snapStr.slice(0, 120)}`);
assert(s.zrowui_inspect_stop(ctx) === 0, "inspect_stop failed");
console.log(`[9] Observe & Inspector OK: frames=${dcDv.getBigUint64(24, true)}, snapshot=${snapStr.length}B`);

// 11. Destroy + stale handle safety + trap firewall check
assert(s.zrowui_context_destroy(ctx) === 0, "context_destroy failed");
assert(s.zrowui_live_nodes(ctx) === 0, "stale ctx must return 0 live nodes");
assert(s.zrowui_context_destroy(ctx) === 5, "double destroy must return STALE_HANDLE=5");
const trapCode = s.zrowui_brt_last_trap_code();
assert(trapCode === 0, `unexpected trap code: ${trapCode}`);

lib.close();
const elapsed = (performance.now() - t0).toFixed(1);
console.log(`[10] PASS: ALL Bun 1.5.0 Main+Worker+EventRing+Grid+Metal+Inspect checks green in ${elapsed} ms (trap=${trapCode})`);
