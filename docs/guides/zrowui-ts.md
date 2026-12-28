The engine is also a library with C functions, `libzrowui.dylib`. A program in another language can load it and drive it. This guide is about TypeScript with Bun.

It is the low level. You create nodes and set their properties by sending bytes, and there is no `view` and `update` as in Blood. If you start a new app, [write it in Blood](/docs/guide/zrowui/). Take this way if you already have a TypeScript app, or if you write a framework on top.

## Make the bindings

```sh
zrowui codegen --out-dir ./generated
```

This writes the numbers and layouts that both sides must agree on. Do not edit these files. Make them again when you update zrowui.

## Load the library

```ts
import { dlopen, FFIType } from "bun:ffi";
import { ABI_HASH } from "./generated/abi.gen.ts";

const { symbols: z } = dlopen("target/libzrowui.dylib", {
  zrowui_abi_hash: { args: [], returns: FFIType.u32 },
  zrowui_context_create: { args: [], returns: FFIType.ptr },
  zrowui_context_destroy: { args: [FFIType.ptr], returns: FFIType.i32 },
});

if (z.zrowui_abi_hash() !== ABI_HASH) throw new Error("The library and the bindings are of different versions");
const ctx = z.zrowui_context_create();
```

Always compare the hash first. With a different version the bytes mean something else.

## How it works

- Changes go in as a **transaction**, a list of numbers that says which nodes to make and what to set.
- Events come out through a **ring**, a piece of memory that both sides read without copying.
- A `Worker` must call `zrowui_brt_thread_enter` before anything else and `zrowui_brt_thread_leave` at the end.

## A plugin instead

If you only want one fast view inside your app, such as an editor, write it in Blood as a [plugin](/docs/guide/zrowui-ai-devtools/#a-plugin). zrowui writes the TypeScript for it, and you use it like a component.

## The details

The [text for agents](/skills/zrowui-ts/SKILL.md) has the exact layouts, the rules for threads and what happens after an error. `tools/verify_dropin_bun.ts` in the repository is a program that uses all of it.
