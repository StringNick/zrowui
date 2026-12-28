"""Files inside a C source, for the generators of the shader sources.

`#embed` where the compiler has it (clang 19, Apple clang 17, gcc 15), because Blood builds no fetched package that holds inline assembly, and as a
dependency of another project the engine is one. Older compilers get the same bytes through `.incbin`.
"""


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
