"""Files inside a C source, for the generators of the shader sources.

`#embed` where the compiler has it (clang 19, Apple clang 17, gcc 15), because Blood builds no fetched package that holds inline assembly, and as a
dependency of another project the engine is one. Older compilers get the same bytes through `.incbin`.
"""


import os


def declare(files: list[tuple[str, str, int, bool]], externs: str) -> str:
    """`files`: symbol, path from the C source, alignment, only for Apple. `<symbol>_start` and `<symbol>_end` are the bytes in both ways."""
    out = ["#ifdef __has_embed", "#ifdef __clang__", '#pragma clang diagnostic ignored "-Wc23-extensions"', "#endif"]
    for symbol, path, align, apple in files:
        out += ["#if defined(__APPLE__)"] if apple else []
        out += [
            f"static const uint8_t {symbol}_start[] __attribute__((aligned({align}))) = {{",
            f'#embed "{path}"',
            "};",
            f"#define {symbol}_end ({symbol}_start + sizeof({symbol}_start))",
        ]
        out += ["#endif"] if apple else []
    return "\n".join([*out, "#else", externs.rstrip("\n"), "#endif"]) + "\n"


def _byte_lines(data: bytes, per_line: int = 24) -> list[str]:
    return [
        "    " + ",".join(str(b) for b in data[i : i + per_line]) + ","
        for i in range(0, len(data), per_line)
    ]


def declare_bytes(files: list[tuple[str, str, int, bool]], base_dir: str) -> str:
    """Like `declare`, but falls back to generated C byte arrays instead of `.incbin` inline assembly.

    Blood compiles external fetched packages with `-fno-gnu-inline-asm`, and Android NDK 26-28 do not define `__has_embed`.
    """
    out = ["#ifdef __has_embed", "#ifdef __clang__", '#pragma clang diagnostic ignored "-Wc23-extensions"', "#endif"]
    for symbol, path, align, apple in files:
        out += ["#if defined(__APPLE__)"] if apple else []
        out += [
            f"static const uint8_t {symbol}_start[] __attribute__((aligned({align}))) = {{",
            f'#embed "{path}"',
            "};",
            f"#define {symbol}_end ({symbol}_start + sizeof({symbol}_start))",
        ]
        out += ["#endif"] if apple else []
    out.append("#else")
    for symbol, path, align, apple in files:
        with open(os.path.join(base_dir, path), "rb") as f:
            data = f.read()
        out += ["#if defined(__APPLE__)"] if apple else []
        out += [
            f"static const uint8_t {symbol}_start[] __attribute__((aligned({align}))) = {{",
            *_byte_lines(data),
            "};",
            f"#define {symbol}_end ({symbol}_start + sizeof({symbol}_start))",
        ]
        out += ["#endif"] if apple else []
    out.append("#endif")
    return "\n".join(out) + "\n"
