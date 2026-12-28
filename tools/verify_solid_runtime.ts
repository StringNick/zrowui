import { dlopen, FFIType, ptr, toArrayBuffer } from "bun:ffi";
import { spawnSync } from "node:child_process";
import { existsSync, mkdtempSync, readFileSync, rmSync } from "node:fs";
import { tmpdir } from "node:os";
import { join, resolve } from "node:path";

// Live reactive TS/Solid-style E2E verification against Blood-built `libzrowui.dylib`
// using generated bindings emitted by `zrowui codegen`.
//   1. Runs `zrowui codegen --out-dir $TMP/gen`
//   2. Dynamically imports generated `abi.gen.ts`, `key-codes.gen.ts`, `style-values.gen.ts`
//   3. Verifies EVERY symbol in `NATIVE_SYMBOLS` resolves in `libzrowui.dylib`
//   4. Runs a reactive signal/memo/effect loop driving Counter + interactive keyed List + TextInput + Modal
//   5. Checks layout, live Metal GPU pixel diffs, 256 KiB EventRing, platform_info, locale, appearance,
//      window stats/chrome/metrics/close, platform_request/poll/take, os_submit/take, inspect_snapshot_json,
//      and asserts `zrowui_brt_last_trap_code() === 0`.

const DYLIB_PATH = resolve(process.env.ZROWUI_DYLIB ?? "target/libzrowui.dylib");
const CLI_PATH = resolve(process.env.ZROWUI_CLI ?? "target/zrowui");
const EVENT_RING_BYTES = 262144;

const OP_CREATE = 1;
const OP_INSERT_BEFORE = 2;
const OP_REMOVE = 3;
const OP_SET_PROP = 5;
const OP_TEXT_SPLICE = 6;
const OP_SET_SEMANTICS = 14;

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
const PROP_FONT_SIZE = 336;

// Minimal Solid-style fine-grained reactivity (signals + effects)
type Subscriber = () => void;
let currentListener: Subscriber | null = null;

function createSignal<T>(initial: T): [() => T, (v: T | ((prev: T) => T)) => void] {
  let value = initial;
  const subs = new Set<Subscriber>();
  const read = (): T => {
    if (currentListener !== null) subs.add(currentListener);
    return value;
  };
  const write = (next: T | ((prev: T) => T)): void => {
    const resolved = typeof next === "function" ? (next as (p: T) => T)(value) : next;
    if (Object.is(resolved, value)) return;
    value = resolved;
    for (const fn of Array.from(subs)) fn();
  };
  return [read, write];
}

function createEffect(fn: () => void): void {
  const run = (): void => {
    const prev = currentListener;
    currentListener = run;
    try {
      fn();
    } finally {
      currentListener = prev;
    }
  };
  run();
}

function assert(cond: unknown, msg: string): asserts cond {
  if (!cond) throw new Error(`ASSERTION FAILED: ${msg}`);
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

function diffPixels(a: Uint8Array, b: Uint8Array, threshold = 10): number {
  let changed = 0;
  for (let i = 0; i + 3 < a.length && i + 3 < b.length; i += 4) {
    if (
      Math.abs(a[i]! - b[i]!) > threshold ||
      Math.abs(a[i + 1]! - b[i + 1]!) > threshold ||
      Math.abs(a[i + 2]! - b[i + 2]!) > threshold
    ) {
      changed++;
    }
  }
  return changed;
}

class TxBuilder {
  words: number[];
  payload: number[] = [];

  constructor(abiHash: number) {
    this.words = [abiHash >>> 0, 0, 0, 0];
  }

  push(op: number, aIdx: number, aGen: number, bLo: number, bHi: number, cLo: number, cHi: number, arg: number) {
    this.words.push(op >>> 0, aIdx >>> 0, aGen >>> 0, bLo >>> 0, bHi >>> 0, cLo >>> 0, cHi >>> 0, arg >>> 0);
    this.words[1] = (this.words[1] ?? 0) + 1;
  }

  create(idx: number, kind: number) {
    this.push(OP_CREATE, idx, 1, 0, 0, 0, 0, kind);
  }

  remove(idx: number) {
    this.push(OP_REMOVE, idx, 1, 0, 0, 0, 0, 0);
  }

  insertBefore(parent: number, child: number) {
    this.push(OP_INSERT_BEFORE, parent, 1, child, 1, 0, 0, 0);
  }

  setProp(idx: number, prop: number, val: bigint) {
    this.push(OP_SET_PROP, idx, 1, prop, 0, Number(val & 0xffffffffn), Number((val >> 32n) & 0xffffffffn), 0);
  }

  textSplice(idx: number, text: string, eraseLen = 0) {
    const enc = new TextEncoder().encode(text);
    const off = this.payload.length;
    for (const byte of enc) this.payload.push(byte);
    this.push(OP_TEXT_SPLICE, idx, 1, 0, eraseLen, off, enc.length, 0);
  }

  finish(): { wordsBuf: Uint8Array; payloadBuf: Uint8Array } {
    this.words[2] = this.payload.length;
    const wb = new Uint8Array(this.words.length * 4);
    const dv = new DataView(wb.buffer);
    for (let i = 0; i < this.words.length; i++) dv.setUint32(i * 4, this.words[i]!, true);
    return { wordsBuf: wb, payloadBuf: new Uint8Array(this.payload) };
  }
}

const t0 = performance.now();
const tmpDir = mkdtempSync(join(tmpdir(), "zrowui-solid-gen-"));

try {
  // 1. Run `zrowui codegen --out-dir $TMP/gen`
  const genOut = join(tmpDir, "gen");
  const res = spawnSync(CLI_PATH, ["codegen", "--out-dir", genOut], { encoding: "utf8" });
  assert(res.status === 0, `zrowui codegen failed (rc=${res.status}): ${res.stderr}`);

  // 2. Dynamically import generated TS bindings
  const abiGen = await import(join(genOut, "abi.gen.ts"));
  const keysGen = await import(join(genOut, "key-codes.gen.ts"));
  const styleGen = await import(join(genOut, "style-values.gen.ts"));
  assert(abiGen.ABI_HASH === 0x9dd9a725, `unexpected ABI_HASH: 0x${abiGen.ABI_HASH.toString(16)}`);
  assert(abiGen.ABI_DOMAIN_COUNT === 18, `expected 18 domains, got ${abiGen.ABI_DOMAIN_COUNT}`);
  assert(keysGen.KEY_CODE_COUNT === 165, `expected 165 key codes, got ${keysGen.KEY_CODE_COUNT}`);
  assert(styleGen.ANIMATABLE_PROPS.length > 10, "expected animatable props");

  // 3. Verify EVERY generated NATIVE_SYMBOLS entry exists in libzrowui.dylib
  const symDef: Record<string, { args: any[]; returns: any }> = {
    zrowui_brt_last_trap_code: { args: [], returns: FFIType.i32 },
  };
  for (const name of abiGen.NATIVE_SYMBOLS as readonly string[]) {
    symDef[name] = { args: [], returns: FFIType.i32 };
  }
  const probeLib = dlopen(DYLIB_PATH, symDef);
  for (const name of abiGen.NATIVE_SYMBOLS as readonly string[]) {
    assert(typeof probeLib.symbols[name] === "function", `missing exported symbol: ${name}`);
  }
  probeLib.close();
  console.log(`[1] Codegen + dlopen symbol audit OK: ${abiGen.NATIVE_SYMBOLS.length} NATIVE_SYMBOLS verified (100% match)`);

  // 4. Open typed FFI interface for live reactive Solid runtime loop
  const lib = dlopen(DYLIB_PATH, {
    zrowui_brt_last_trap_code: { args: [], returns: FFIType.i32 },
    zrowui_abi_hash: { args: [], returns: FFIType.u32 },
    zrowui_context_create: { args: [], returns: FFIType.ptr },
    zrowui_context_destroy: { args: [FFIType.ptr], returns: FFIType.i32 },
    zrowui_font_register_bytes: {
      args: [FFIType.ptr, FFIType.ptr, FFIType.u32, FFIType.u32, FFIType.u32, FFIType.ptr, FFIType.u32],
      returns: FFIType.i32,
    },
    zrowui_events_open: { args: [FFIType.ptr, FFIType.ptr], returns: FFIType.i32 },
    zrowui_events_get_stats: { args: [FFIType.ptr, FFIType.ptr], returns: FFIType.i32 },
    zrowui_submit: { args: [FFIType.ptr, FFIType.ptr, FFIType.u32, FFIType.ptr, FFIType.u32, FFIType.ptr], returns: FFIType.i32 },
    zrowui_live_nodes: { args: [FFIType.ptr], returns: FFIType.u32 },
    zrowui_node_text: { args: [FFIType.ptr, FFIType.u32, FFIType.u32, FFIType.ptr, FFIType.u32, FFIType.ptr], returns: FFIType.i32 },
    zrowui_node_transform: { args: [FFIType.ptr, FFIType.u32, FFIType.u32, FFIType.ptr], returns: FFIType.i32 },
    zrowui_node_semantics: { args: [FFIType.ptr, FFIType.u32, FFIType.u32, FFIType.ptr, FFIType.u32, FFIType.ptr], returns: FFIType.i32 },
    zrowui_compute_layout: { args: [FFIType.ptr, FFIType.u32, FFIType.u32, FFIType.f32, FFIType.f32], returns: FFIType.i32 },
    zrowui_read_rects: { args: [FFIType.ptr, FFIType.u32, FFIType.u32, FFIType.ptr, FFIType.u32, FFIType.ptr], returns: FFIType.i32 },
    zrowui_render_rgba: {
      args: [FFIType.ptr, FFIType.u32, FFIType.u32, FFIType.u32, FFIType.u32, FFIType.u32, FFIType.ptr, FFIType.u32],
      returns: FFIType.i32,
    },
    zrowui_platform_info: { args: [FFIType.ptr, FFIType.u32], returns: FFIType.i32 },
    zrowui_locale_preferred: { args: [FFIType.ptr, FFIType.u32, FFIType.ptr], returns: FFIType.i32 },
    zrowui_appearance_current: { args: [FFIType.ptr, FFIType.ptr], returns: FFIType.i32 },
    zrowui_platform_request: {
      args: [FFIType.ptr, FFIType.u32, FFIType.u32, FFIType.u32, FFIType.ptr, FFIType.u32, FFIType.ptr, FFIType.u32, FFIType.ptr],
      returns: FFIType.i32,
    },
    zrowui_platform_poll: { args: [FFIType.ptr, FFIType.ptr, FFIType.u32, FFIType.ptr], returns: FFIType.i32 },
    zrowui_platform_take: {
      args: [FFIType.ptr, FFIType.u32, FFIType.u32, FFIType.u32, FFIType.ptr, FFIType.u32, FFIType.ptr],
      returns: FFIType.i32,
    },
    zrowui_window_get_stats: { args: [FFIType.ptr, FFIType.u32, FFIType.u32, FFIType.ptr, FFIType.u32], returns: FFIType.i32 },
    zrowui_window_chrome_get: { args: [FFIType.ptr, FFIType.u32, FFIType.u32, FFIType.ptr, FFIType.u32], returns: FFIType.i32 },
    zrowui_window_metrics_get: { args: [FFIType.ptr, FFIType.u32, FFIType.u32, FFIType.u32, FFIType.ptr, FFIType.u32], returns: FFIType.i32 },
    zrowui_window_txn_frame_get: {
      args: [FFIType.ptr, FFIType.u32, FFIType.u32, FFIType.u32, FFIType.u32, FFIType.ptr, FFIType.u32],
      returns: FFIType.i32,
    },
    zrowui_window_close: { args: [FFIType.ptr, FFIType.u32, FFIType.u32], returns: FFIType.i32 },
    zrowui_context_metrics_get: { args: [FFIType.ptr, FFIType.u32, FFIType.ptr, FFIType.u32], returns: FFIType.i32 },
    zrowui_loop_get_state: { args: [FFIType.ptr, FFIType.ptr], returns: FFIType.i32 },
    zrowui_app_set_quit_handler: { args: [FFIType.ptr, FFIType.u32], returns: FFIType.i32 },
    zrowui_app_ack_quit: { args: [FFIType.ptr, FFIType.u32], returns: FFIType.i32 },
    zrowui_os_submit: { args: [FFIType.ptr, FFIType.u32, FFIType.ptr, FFIType.u32, FFIType.ptr], returns: FFIType.i32 },
    zrowui_os_take: { args: [FFIType.ptr, FFIType.u64, FFIType.ptr, FFIType.u32, FFIType.ptr], returns: FFIType.i32 },
    zrowui_inspect_start: { args: [FFIType.ptr, FFIType.u32], returns: FFIType.i32 },
    zrowui_inspect_snapshot_json: {
      args: [FFIType.ptr, FFIType.u32, FFIType.u32, FFIType.u32, FFIType.u32, FFIType.ptr, FFIType.u32, FFIType.ptr],
      returns: FFIType.i32,
    },
    zrowui_inspect_stop: { args: [FFIType.ptr], returns: FFIType.i32 },
  });
  const s = lib.symbols;
  const ctx = s.zrowui_context_create();
  assert(ctx !== null && ctx !== 0, "context_create failed");

  // Register font so text renders cleanly on live Metal GPU
  const fontCandidates = [
    ...(process.env.ZROWUI_FONT_PATH ? [process.env.ZROWUI_FONT_PATH] : []),
    "/System/Library/Fonts/Supplemental/Arial.ttf",
  ];
  for (const fp of fontCandidates) {
    if (existsSync(fp)) {
      const fam = new TextEncoder().encode("Sans");
      const bytes = new Uint8Array(readFileSync(fp));
      assert(s.zrowui_font_register_bytes(ctx, ptr(fam), fam.byteLength, 400, 0, ptr(bytes), bytes.byteLength) === 0, "font register failed");
      break;
    }
  }

  // Open 256 KiB EventRing
  const ringInfo = new Uint8Array(16);
  assert(s.zrowui_events_open(ctx, ptr(ringInfo)) === 0, "events_open failed");
  const rdv = new DataView(ringInfo.buffer);
  const ringAddr = rdv.getBigUint64(0, true);
  const ringBytes = rdv.getUint32(8, true);
  assert(ringBytes === EVENT_RING_BYTES, `ring bytes mismatch: ${ringBytes}`);
  assert(ringAddr > 0n && ringAddr <= BigInt(Number.MAX_SAFE_INTEGER), `ringAddr out of safe integer range: 0x${ringAddr.toString(16)}`);
  const ringView = new Uint8Array(toArrayBuffer(Number(ringAddr) as any, 0, ringBytes));
  assert(ringView.byteLength === EVENT_RING_BYTES, "EventRing mapping failed");

  // Blood `@export` `std.ffi.Ptr<u8>` / `MutPtr<u8>` parameters reject NULL (trap 9);
  // pass a non-null 1-byte sentinel whenever `len == 0` (matches `verify_dropin_bun.ts`).
  const EMPTY = new Uint8Array(1);

  // Helper to submit wire transactions synchronously
  const submitTx = (tx: TxBuilder) => {
    const { wordsBuf, payloadBuf } = tx.finish();
    const failOut = new Uint8Array(4);
    const rc = s.zrowui_submit(
      ctx,
      ptr(wordsBuf),
      wordsBuf.byteLength / 4,
      payloadBuf.byteLength > 0 ? ptr(payloadBuf) : ptr(EMPTY),
      payloadBuf.byteLength,
      ptr(failOut),
    );
    assert(rc === 0, `zrowui_submit failed rc=${rc} failed_op=${new DataView(failOut.buffer).getUint32(0, true)}`);
  };

  // Solid-style reactive state: Counter + interactive list + TextInput + Modal
  const [count, setCount] = createSignal(0);
  const [items, setItems] = createSignal<string[]>(["Alpha", "Beta"]);
  const [query, setQuery] = createSignal("hello");
  const [modalOpen, setModalOpen] = createSignal(false);

  const W = 400;
  const H = 300;
  const winBuf = new Uint8Array(W * H * 4);
  const prevNodes = new Set<number>();

  // Mount root window + persistent chrome + reactive subtree driven by createEffect
  const initTx = new TxBuilder(abiGen.ABI_HASH);
  initTx.create(0, NODE_KIND_WINDOW);
  initTx.setProp(0, PROP_DIRECTION, 0n);
  initTx.setProp(0, PROP_WIDTH, pxVal(W));
  initTx.setProp(0, PROP_HEIGHT, pxVal(H));
  initTx.setProp(0, PROP_PADDING_TOP, pxVal(12));
  initTx.setProp(0, PROP_PADDING_LEFT, pxVal(12));
  initTx.setProp(0, PROP_GAP_ROW, BigInt(f32Bits(8)));
  initTx.setProp(0, PROP_BACKGROUND, rgbaWord(15, 23, 42, 255));

  // Counter card (1) + text (2)
  initTx.create(1, NODE_KIND_VIEW);
  initTx.create(2, NODE_KIND_TEXT_NODE);
  initTx.insertBefore(0, 1);
  initTx.insertBefore(1, 2);
  initTx.setProp(1, PROP_WIDTH, pxVal(220));
  initTx.setProp(1, PROP_HEIGHT, pxVal(40));
  initTx.setProp(1, PROP_BACKGROUND, rgbaWord(37, 99, 235, 255));
  initTx.setProp(1, PROP_POINTER, 1n);
  initTx.setProp(1, PROP_FONT_SIZE, BigInt(f32Bits(18)));
  initTx.setProp(1, PROP_TEXT_COLOR, rgbaWord(255, 255, 255, 255));

  // List container (3)
  initTx.create(3, NODE_KIND_VIEW);
  initTx.insertBefore(0, 3);
  initTx.setProp(3, PROP_WIDTH, pxVal(300));
  initTx.setProp(3, PROP_DIRECTION, 0n);
  initTx.setProp(3, PROP_GAP_ROW, BigInt(f32Bits(4)));

  // TextInput box (4) + text (5)
  initTx.create(4, NODE_KIND_VIEW);
  initTx.create(5, NODE_KIND_TEXT_NODE);
  initTx.insertBefore(0, 4);
  initTx.insertBefore(4, 5);
  initTx.setProp(4, PROP_WIDTH, pxVal(260));
  initTx.setProp(4, PROP_HEIGHT, pxVal(34));
  initTx.setProp(4, PROP_BACKGROUND, rgbaWord(30, 41, 59, 255));
  initTx.setProp(4, PROP_FOCUSABLE, 1n);
  initTx.setProp(4, PROP_FONT_SIZE, BigInt(f32Bits(14)));
  initTx.setProp(4, PROP_TEXT_COLOR, rgbaWord(226, 232, 240, 255));
  submitTx(initTx);

  let lastCountLen = 0;
  let lastQueryLen = 0;
  let flushCount = 0;
  const renderNow = (): Uint8Array => {
    assert(s.zrowui_compute_layout(ctx, 0, 1, W, H) === 0, "compute_layout failed");
    const out = new Uint8Array(W * H * 4);
    assert(s.zrowui_render_rgba(ctx, 0, 1, W, H, 0xff000000, ptr(out), out.byteLength) === 0, "render_rgba failed");
    flushCount++;
    return out;
  };

  const utf8Enc = new TextEncoder();
  const utf8Len = (str: string): number => utf8Enc.encode(str).byteLength;

  createEffect(() => {
    const c = count();
    const label = `Count: ${c}`;
    const tx = new TxBuilder(abiGen.ABI_HASH);
    tx.setProp(1, PROP_BACKGROUND, c > 0 ? rgbaWord(22, 163, 74, 255) : rgbaWord(37, 99, 235, 255));
    tx.textSplice(2, label, lastCountLen);
    lastCountLen = utf8Len(label);
    submitTx(tx);
  });

  createEffect(() => {
    const q = query();
    const tx = new TxBuilder(abiGen.ABI_HASH);
    tx.textSplice(5, q, lastQueryLen);
    lastQueryLen = utf8Len(q);
    submitTx(tx);
  });

  let nextNodeId = 6;
  const allocNode = (): number => nextNodeId++;
  const mountedRows: Array<{ rowId: number; textId: number; textLen: number }> = [];

  createEffect(() => {
    const list = items();
    const tx = new TxBuilder(abiGen.ABI_HASH);
    // Solid-style in-place keyed/indexed reconciliation: update existing, append new, unlink removed
    const shared = Math.min(mountedRows.length, list.length);
    for (let i = 0; i < shared; i++) {
      const slot = mountedRows[i]!;
      const next = list[i]!;
      tx.textSplice(slot.textId, next, slot.textLen);
      slot.textLen = utf8Len(next);
    }
    for (let i = mountedRows.length; i < list.length; i++) {
      const rowId = allocNode();
      const textId = allocNode();
      const entry = list[i]!;
      tx.create(rowId, NODE_KIND_VIEW);
      tx.create(textId, NODE_KIND_TEXT_NODE);
      tx.insertBefore(3, rowId);
      tx.insertBefore(rowId, textId);
      tx.setProp(rowId, PROP_WIDTH, pxVal(260));
      tx.setProp(rowId, PROP_HEIGHT, pxVal(24));
      tx.setProp(rowId, PROP_BACKGROUND, rgbaWord(51, 65, 85, 255));
      tx.setProp(rowId, PROP_TEXT_COLOR, rgbaWord(248, 250, 252, 255));
      tx.setProp(rowId, PROP_FONT_SIZE, BigInt(f32Bits(13)));
      tx.textSplice(textId, entry);
      mountedRows.push({ rowId, textId, textLen: utf8Len(entry) });
    }
    while (mountedRows.length > list.length) {
      const old = mountedRows.pop()!;
      tx.remove(old.textId);
      tx.remove(old.rowId);
    }
    submitTx(tx);
  });

  let modalRowId = 0;
  let modalTextId = 0;
  let modalMounted = false;
  createEffect(() => {
    const open = modalOpen();
    const tx = new TxBuilder(abiGen.ABI_HASH);
    if (open && !modalMounted) {
      modalRowId = allocNode();
      modalTextId = allocNode();
      tx.create(modalRowId, NODE_KIND_VIEW);
      tx.create(modalTextId, NODE_KIND_TEXT_NODE);
      tx.insertBefore(0, modalRowId);
      tx.insertBefore(modalRowId, modalTextId);
      tx.setProp(modalRowId, PROP_WIDTH, pxVal(280));
      tx.setProp(modalRowId, PROP_HEIGHT, pxVal(64));
      tx.setProp(modalRowId, PROP_BACKGROUND, rgbaWord(185, 28, 28, 255));
      tx.setProp(modalRowId, PROP_TEXT_COLOR, rgbaWord(255, 255, 255, 255));
      tx.setProp(modalRowId, PROP_FONT_SIZE, BigInt(f32Bits(16)));
      tx.textSplice(modalTextId, "MODAL OPEN");
      submitTx(tx);
      modalMounted = true;
    } else if (!open && modalMounted) {
      tx.remove(modalTextId);
      tx.remove(modalRowId);
      submitTx(tx);
      modalMounted = false;
    }
  });

  // Initial Metal GPU frame
  const f0 = renderNow();
  // Drive reactive updates: Counter + List + TextInput + Modal
  setCount((n) => n + 5);
  const f1 = renderNow();
  const dCounter = diffPixels(f0, f1);
  assert(dCounter > 500, `counter reactive update expected pixel diff > 500, got ${dCounter}`);

  setItems(["Alpha", "Beta", "Gamma", "Delta"]);
  setQuery("typed via solid signal");
  const f2 = renderNow();
  const dList = diffPixels(f1, f2);
  assert(dList > 500, `list+input reactive update expected pixel diff > 500, got ${dList}`);

  setModalOpen(true);
  const f3 = renderNow();
  const dModal = diffPixels(f2, f3);
  assert(dModal > 1000, `modal open expected pixel diff > 1000, got ${dModal}`);

  // Verify live text readback
  const tb = new Uint8Array(64);
  const tl = new Uint8Array(4);
  assert(s.zrowui_node_text(ctx, 5, 1, ptr(tb), 64, ptr(tl)) === 0, "node_text(5) failed");
  const qText = new TextDecoder().decode(tb.subarray(0, new DataView(tl.buffer).getUint32(0, true)));
  assert(qText === "typed via solid signal", `expected updated query text, got "${qText}"`);
  console.log(`[2] Reactive Solid loop OK: flushes=${flushCount}, dCounter=${dCounter}, dList=${dList}, dModal=${dModal}, liveNodes=${s.zrowui_live_nodes(ctx)}`);

  // 5. Real macOS platform services (`platform_info`, `locale`, `appearance`, `platform_request/poll/take`, `os_submit/take`)
  const pinfo = new Uint8Array(36);
  assert(s.zrowui_platform_info(ptr(pinfo), 36) === 0, "platform_info failed");
  const pdv = new DataView(pinfo.buffer);
  const servicesBuilt = pdv.getUint32(16, true);
  const servicesLive = pdv.getUint32(20, true);
  const servicesState = pdv.getUint32(24, true);
  assert(servicesBuilt !== 0 && servicesLive === servicesBuilt && servicesState === 2, `expected real macOS service bits, got built=0x${servicesBuilt.toString(16)} live=0x${servicesLive.toString(16)} state=${servicesState}`);

  const locBuf = new Uint8Array(64);
  const locLen = new Uint8Array(4);
  assert(s.zrowui_locale_preferred(ptr(locBuf), 64, ptr(locLen)) === 0, "locale_preferred failed");
  const locale = new TextDecoder().decode(locBuf.subarray(0, new DataView(locLen.buffer).getUint32(0, true)));

  const appBuf = new Uint8Array(128);
  assert(s.zrowui_appearance_current(ctx, ptr(appBuf)) === 0, "appearance_current failed");

  // Platform bus: Screens.list (service=22, op=1) -> poll -> take
  const reqIdBuf = new Uint8Array(8);
  assert(s.zrowui_platform_request(ctx, 22, 1, 0, ptr(EMPTY), 0, ptr(EMPTY), 0, ptr(reqIdBuf)) === 0, "platform_request(screens.list) failed");
  const pollBuf = new Uint8Array(24 * 4);
  const pollCountBuf = new Uint8Array(4);
  assert(s.zrowui_platform_poll(ctx, ptr(pollBuf), 4, ptr(pollCountBuf)) === 0, "platform_poll failed");
  const pollCount = new DataView(pollCountBuf.buffer).getUint32(0, true);
  assert(pollCount === 1, `expected 1 completion, got ${pollCount}`);
  const compDv = new DataView(pollBuf.buffer);
  const cid = compDv.getBigUint64(0, true);
  const cstatus = compDv.getInt32(8, true);
  const clen = compDv.getUint32(16, true);
  assert(cstatus === 0 && clen >= 16, `screens completion bad status=${cstatus} len=${clen}`);
  const screensBuf = new Uint8Array(clen);
  const takenLenBuf = new Uint8Array(4);
  assert(s.zrowui_platform_take(ctx, Number(cid & 0xffffffffn), Number((cid >> 32n) & 0xffffffffn), 0, ptr(screensBuf), clen, ptr(takenLenBuf)) === 0, "platform_take failed");
  const sdv = new DataView(screensBuf.buffer);
  const screenCount = sdv.getUint32(4, true);
  assert(sdv.getUint32(0, true) === 1 && screenCount >= 1, `expected real macOS display count >= 1, got ${screenCount}`);

  // Platform bus: Clipboard.changeCount (service=1, op=3)
  assert(s.zrowui_platform_request(ctx, 1, 3, 0, ptr(EMPTY), 0, ptr(EMPTY), 0, ptr(reqIdBuf)) === 0, "platform_request(clipboard.changeCount) failed");
  assert(s.zrowui_platform_poll(ctx, ptr(pollBuf), 4, ptr(pollCountBuf)) === 0, "clipboard poll failed");
  assert(new DataView(pollBuf.buffer).getInt32(8, true) === 0, "clipboard changeCount status != 0");
  const ccId = new DataView(pollBuf.buffer).getBigUint64(0, true);
  const ccBuf = new Uint8Array(8);
  assert(s.zrowui_platform_take(ctx, Number(ccId & 0xffffffffn), Number((ccId >> 32n) & 0xffffffffn), 0, ptr(ccBuf), 8, ptr(takenLenBuf)) === 0, "clipboard take failed");

  // Platform bus: URL validation refusal for disallowed scheme
  const badUrl = new TextEncoder().encode("javascript:alert(1)");
  assert(s.zrowui_platform_request(ctx, 3, 1, 0, ptr(EMPTY), 0, ptr(badUrl), badUrl.byteLength, ptr(reqIdBuf)) === 0, "url enqueue failed");
  assert(s.zrowui_platform_poll(ctx, ptr(pollBuf), 4, ptr(pollCountBuf)) === 0, "url poll failed");
  assert(new DataView(pollBuf.buffer).getInt32(8, true) === 1, "javascript: URL must be refused with ST_INVALID_ARG=1");

  // OS service: real macOS KeychainAvailable (OsOp.KeychainAvailable = 5) -> take
  const ticketBuf = new Uint8Array(8);
  assert(s.zrowui_os_submit(ctx, 5, ptr(EMPTY), 0, ptr(ticketBuf)) === 0, "os_submit(KeychainAvailable) failed");
  const ticket = new DataView(ticketBuf.buffer).getBigUint64(0, true);
  const osOut = new Uint8Array(16);
  const osLen = new Uint8Array(4);
  assert(s.zrowui_os_take(ctx, ticket, ptr(osOut), 16, ptr(osLen)) === 0, "os_take failed");
  assert(new DataView(osOut.buffer).getUint32(0, true) === 0 && new DataView(osOut.buffer).getUint32(4, true) === 1, "keychain available should return ok+BOOL");

  // Window stats, chrome, metrics, txn_frame, node transform/semantics, inspect snapshot, app ack quit, close
  const wstats = new Uint8Array(120);
  assert(s.zrowui_window_get_stats(ctx, 0, 1, ptr(wstats), 120) === 0, "window_get_stats failed");
  const wchrome = new Uint8Array(24);
  assert(s.zrowui_window_chrome_get(ctx, 0, 1, ptr(wchrome), 24) === 0, "window_chrome_get failed");
  const wmetrics = new Uint8Array(64);
  assert(s.zrowui_window_metrics_get(ctx, 0, 1, 1000, ptr(wmetrics), 64) === 0, "window_metrics_get failed");
  const wtxn = new Uint8Array(32);
  assert(s.zrowui_window_txn_frame_get(ctx, 0, 1, 1, 0, ptr(wtxn), 32) === 0, "window_txn_frame_get failed");
  const cmetrics = new Uint8Array(64);
  assert(s.zrowui_context_metrics_get(ctx, 1000, ptr(cmetrics), 64) === 0, "context_metrics_get failed");
  const tf = new Float32Array(6);
  assert(s.zrowui_node_transform(ctx, 1, 1, ptr(tf)) === 0 && tf[0] === 1 && tf[3] === 1, "node_transform failed");
  const semLen = new Uint8Array(4);
  assert(s.zrowui_node_semantics(ctx, 1, 1, ptr(EMPTY), 0, ptr(semLen)) === 0, "node_semantics failed");

  assert(s.zrowui_app_set_quit_handler(ctx, 1) === 0, "app_set_quit_handler failed");
  assert(s.zrowui_app_ack_quit(ctx, 1) === 0, "app_ack_quit failed");
  const lstate = new Uint8Array(4);
  assert(s.zrowui_loop_get_state(ctx, ptr(lstate)) === 0, "loop_get_state failed");

  assert(s.zrowui_inspect_start(ctx, 3) === 0, "inspect_start failed");
  const snapBuf = new Uint8Array(32768);
  const snapLen = new Uint8Array(4);
  assert(s.zrowui_inspect_snapshot_json(ctx, 0, 1, 10, 0, ptr(snapBuf), 32768, ptr(snapLen)) === 0, "inspect_snapshot_json failed");
  const snapJson = new TextDecoder().decode(snapBuf.subarray(0, new DataView(snapLen.buffer).getUint32(0, true)));
  assert(snapJson.includes("MODAL OPEN"), `modal missing from inspect snapshot: ${snapJson.slice(0, 200)}`);
  assert(s.zrowui_inspect_stop(ctx) === 0, "inspect_stop failed");

  // Close window & destroy context
  assert(s.zrowui_window_close(ctx, 0, 1) === 0, "window_close failed");
  assert(s.zrowui_window_get_stats(ctx, 0, 1, ptr(wstats), 120) === 5, "closed window expected ST_STALE_HANDLE=5");
  assert(s.zrowui_context_destroy(ctx) === 0, "context_destroy failed");
  const trap = s.zrowui_brt_last_trap_code();
  assert(trap === 0, `unexpected trap code: ${trap}`);
  lib.close();

  const evStats = { ringBytes, locale, servicesBuilt: `0x${servicesBuilt.toString(16)}`, screens: screenCount };
  const elapsed = (performance.now() - t0).toFixed(1);
  console.log(`[3] Real macOS shims + window/platform/OS/inspect OK: ${JSON.stringify(evStats)}, snapshot=${snapJson.length}B`);
  console.log(`[4] PASS: ALL reactive Solid runtime checks green in ${elapsed} ms (exports=${abiGen.NATIVE_SYMBOLS.length}, trap=${trap})`);
} finally {
  rmSync(tmpDir, { recursive: true, force: true });
}
