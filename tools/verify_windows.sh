#!/bin/sh
# Deterministic Windows x86_64 and arm64 cross-verification lever for zrowui.
# Proves on a macOS/Linux host (with Zig 0.17+ and Blood 0.0.29+):
#   1. Every Windows C shim across all 10 FFI packages compiles cleanly (-Wall -Wextra)
#      and links together into a single PE32+ DLL for BOTH x86_64 and aarch64 with
#      zero duplicate symbols and zero unresolved Win32/D3D12/DXGI/DWrite/WASAPI/UIA/HarfBuzz symbols.
#   2. Blood emits clean Windows MSVC LLVM IR (--target windows-x64 and windows-arm64)
#      with zero Objective-C (.m) files and zero leaked macOS/Metal/Linux symbol declarations.
#
# Usage:
#   tools/verify_windows.sh                 # full check (C/PE link + Blood IR)
#   tools/verify_windows.sh --c-only        # C compile + combined PE32+ DLL link only
#   tools/verify_windows.sh --ir-only       # Blood Windows x64 + arm64 LLVM IR audit only
set -eu

command -v blood >/dev/null || { echo "blood is not in PATH: open a new shell after its installer, or see https://ui.zrow.dev/docs/quickstart/" >&2; exit 1; }

SCRIPT_DIR=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
REPO_ROOT=$(CDPATH= cd -- "$SCRIPT_DIR/.." && pwd)
cd "$REPO_ROOT"

RUN_C=1
RUN_IR=1
for arg in "$@"; do
    case "$arg" in
        --c-only) RUN_IR=0 ;;
        --ir-only) RUN_C=0 ;;
        -h|--help)
            sed -n '2,13p' "$0"
            exit 0
            ;;
        *)
            echo "error: unknown flag '$arg'" >&2
            exit 2
            ;;
    esac
done

TMP=$(mktemp -d "${TMPDIR:-/tmp}/zrowui_win_verify.XXXXXX")
cleanup() { rm -rf "$TMP"; }
trap cleanup EXIT INT TERM

check_c_arch() {
    arch_name="$1"
    zig_target="$2"
    obj_dir="$TMP/obj_${arch_name}"
    mkdir -p "$obj_dir"

    echo "=== [C/PE] Compiling all Windows C shims for ${arch_name} (${zig_target}) ==="
    COMMON_FLAGS="-target ${zig_target} -std=c11 -O2 -Wall -Wextra -DWIN32_LEAN_AND_MEAN -DCOBJMACROS -DUNICODE -D_UNICODE"

    # Compile each package with its exact package-local include dirs, all files at the same time.
    pids=""
    compile_pkg() {
        pkg_tag="$1"
        inc_flags="$2"
        shift 2
        idx=0
        for src in "$@"; do
            idx=$((idx + 1))
            base=$(basename "$src" .c)
            # shellcheck disable=SC2086
            zig cc $COMMON_FLAGS $inc_flags -c "$src" -o "$obj_dir/${pkg_tag}_${idx}_${base}.o" &
            pids="$pids $!"
        done
    }

    compile_pkg ffi "-Ipkg/ffi_shims/c" \
        pkg/ffi_shims/c/event_ring.c \
        pkg/ffi_shims/c/dl_shim.c \
        pkg/ffi_shims/c/thread_shim.c \
        pkg/ffi_shims/c/incbin_shim.c \
        pkg/ffi_shims/c/objc_probe_stub.c

    compile_pkg ext "-Ipkg/ext/c" \
        pkg/ext/c/ext_trampoline.c

    compile_pkg measure "-Ipkg/measure/c" \
        pkg/measure/c/process_counters.c

    compile_pkg haptics "-Ipkg/haptics/c" \
        pkg/haptics/c/haptics.c

    compile_pkg secrets "-Ipkg/secrets/c" \
        pkg/secrets/c/secrets_windows.c \
        pkg/secrets/c/secrets_android.c

    compile_pkg text "-Ipkg/text_engine/c -Ipkg/text_engine/c/harfbuzz" \
        pkg/text_engine/c/hb_bridge.c \
        pkg/text_engine/c/dl_bridge.c
    # Pure-C DirectWrite shim must compile cleanly under -Wall -Wextra -Werror.
    # shellcheck disable=SC2086
    zig cc $COMMON_FLAGS -Werror -Ipkg/text_engine/c -c pkg/text_engine/c/win_dwrite.c -o "$obj_dir/win_dwrite.o" &
    pids="$pids $!"

    compile_pkg host "-Ipkg/host/c" \
        pkg/host/c/zh_core.c \
        pkg/host/c/zh_motion.c \
        pkg/host/c/zh_cpu_boot.c \
        pkg/host/android/c/host_android.c

    compile_pkg metal "-Ipkg/gpu_metal/c" \
        pkg/gpu_metal/c/metal_absent.c

    compile_pkg vk "-Ipkg/gpu_vulkan/c" \
        pkg/gpu_vulkan/c/vk_dl_bridge.c \
        pkg/gpu_vulkan/c/vk_spv_embed.c

    compile_pkg d3d12 "-Ipkg/gpu_d3d12/c" \
        pkg/gpu_d3d12/c/d3d12_shaders_embed.c \
        pkg/gpu_d3d12/c/d3d12_dxbc.c \
        pkg/gpu_d3d12/c/d3d12_device.c \
        pkg/gpu_d3d12/c/d3d12_resources.c \
        pkg/gpu_d3d12/c/d3d12_surface.c \
        pkg/gpu_d3d12/c/d3d12_bridge.c
    # Pure-C D3D12 shader reflection shim must compile cleanly under -Wall -Wextra -Werror.
    # shellcheck disable=SC2086
    zig cc $COMMON_FLAGS -Werror -Ipkg/gpu_d3d12/c -c pkg/gpu_d3d12/c/d3d12_reflect.c -o "$obj_dir/d3d12_reflect.o" &
    pids="$pids $!"

    compile_pkg win "-Ipkg/platform_windows/c" \
        pkg/platform_windows/c/win_loop.c \
        pkg/platform_windows/c/win_window.c \
        pkg/platform_windows/c/win_input.c \
        pkg/platform_windows/c/win_clipboard_dnd.c \
        pkg/platform_windows/c/win_tray_menu.c \
        pkg/platform_windows/c/win_services.c \
        pkg/platform_windows/c/win_audio.c \
        pkg/platform_windows/c/win_ax.c

    compile_pkg ui "-Ipkg/zrowui_ui/c" \
        pkg/zrowui_ui/c/ui_host_shim.c \
        pkg/zrowui_ui/c/host_win.c

    compile_pkg abi "-Ipkg/root_abi/c" \
        pkg/root_abi/c/abi_handles.c

    for pid in $pids; do wait "$pid" || { echo "FAIL: a C file does not compile (${arch_name})" >&2; exit 1; }; done
    obj_count=$(ls -1 "$obj_dir"/*.o | wc -l | tr -d ' ')
    echo "  compiled ${obj_count} COFF objects (${arch_name})"

    hb_lib_dir="pkg/text_engine/lib/windows-${arch_name}-gnu"
    if [ ! -f "$hb_lib_dir/libzrowui_harfbuzz.a" ]; then
        echo "FAIL: missing prebuilt HarfBuzz archive $hb_lib_dir/libzrowui_harfbuzz.a (run tools/build_harfbuzz.sh --target windows-${arch_name})" >&2
        exit 1
    fi

    dll_out="$TMP/zrowui_shims_${arch_name}.dll"
    # Link every Windows package together into one PE32+ DLL to prove zero collisions
    # and zero unresolved Win32/COM/D3D12/DirectWrite/WASAPI/UIA/HarfBuzz symbols.
    # shellcheck disable=SC2086
    zig cc -target "${zig_target}" -shared "$obj_dir"/*.o -L"$hb_lib_dir" -lzrowui_harfbuzz -lc++ \
        -luser32 -lgdi32 -ldwmapi -lshell32 -lole32 -loleaut32 -luuid \
        -limm32 -ladvapi32 -lshcore -luxtheme -lmmdevapi -lavrt \
        -luiautomationcore -lwinhttp -lbcrypt -lpsapi -lws2_32 -lkernel32 \
        -o "$dll_out"

    file_desc=$(file "$dll_out")
    dll_bytes=$(wc -c < "$dll_out" | tr -d ' ')
    echo "  linked combined PE32+ DLL (${arch_name}): ${dll_bytes} bytes — ${file_desc}"
}

check_ir_target() {
    blood_target="$1"
    echo "=== [Blood IR] Emitting & auditing ${blood_target} ==="
    for app in app/counter_demo app/jobs_demo app/gallery_demo app/notes_demo app/zrowui_cli; do
        name=$(basename "$app")
        out="$TMP/${name}_${blood_target}.ll"
        blood build "$app" --target "$blood_target" --emit ir -o "$out" >/dev/null
        shards=$(ls -1 "$out"/*.ll | wc -l | tr -d ' ')
        m_files=$(find "$out" -name "*.m" 2>/dev/null | wc -l | tr -d ' ')
        mac_leaks=$(grep -rnE "declare .*@(zmb_|zr_mtl_|zl_)" "$out"/*.ll 2>/dev/null | wc -l | tr -d ' ')
        win_decls=$(grep -rnE "declare .*@(zwb_|zr_d3d12_)" "$out"/*.ll 2>/dev/null | wc -l | tr -d ' ')
        echo "  ${name} (${blood_target}): shards=${shards} objc_files=${m_files} mac_leaks=${mac_leaks} win_decls=${win_decls}"
        if [ "$m_files" != "0" ] || [ "$mac_leaks" != "0" ]; then
            echo "FAIL: macOS/ObjC leak detected in ${name} (${blood_target})" >&2
            grep -rnE "declare .*@(zmb_|zr_mtl_|zl_)" "$out"/*.ll 2>/dev/null | head -20 >&2 || true
            exit 1
        fi
        if [ "$win_decls" = "0" ]; then
            echo "FAIL: expected Windows symbols in ${name} (${blood_target})" >&2
            exit 1
        fi
    done
}

check_win_cc() {
    echo "=== [wincc] Testing tools/windows/cc.c rewrite & -L preservation ==="
    cc_dir="$TMP/wincc_test"
    mkdir -p "$cc_dir/vendor/lib/windows-x64" "$cc_dir/vendor/lib/windows-x64-gnu"
    wincc="$cc_dir/wincc"
    host_cc="${CC:-cc}"
    "$host_cc" -O2 -Wall -Wextra -Werror tools/windows/cc.c -o "$wincc"
    zig cc -target x86_64-windows-gnu -O2 -Wall -Wextra -Werror tools/windows/cc.c -o "$cc_dir/cc.exe"

    hb_gnu="pkg/text_engine/lib/windows-x64-gnu/libzrowui_harfbuzz.a"
    if [ ! -f "$hb_gnu" ]; then
        echo "FAIL: missing $hb_gnu" >&2
        exit 1
    fi
    cp "$hb_gnu" "$cc_dir/vendor/lib/windows-x64-gnu/libzrowui_harfbuzz.a"
    # Poison the MSVC .lib so linking fails if cc.c fails to substitute the GNU archive.
    printf 'not a gnu archive\n' > "$cc_dir/vendor/lib/windows-x64/zrowui_harfbuzz.lib"
    # Place libfoo.a ONLY in windows-x64 so rewriting -L to -gnu breaks -lfoo.
    cat > "$cc_dir/foo.c" <<'EOF'
int zr_test_foo(void) { return 42; }
EOF
    zig cc -target x86_64-windows-gnu -c "$cc_dir/foo.c" -o "$cc_dir/foo.o"
    zig ar rcs "$cc_dir/vendor/lib/windows-x64/libfoo.a" "$cc_dir/foo.o"

    cat > "$cc_dir/main.c" <<'EOF'
extern void *hb_buffer_create(void);
extern void hb_buffer_destroy(void *);
extern int zr_test_foo(void);
int main(void) {
    void *b = hb_buffer_create();
    if (b) hb_buffer_destroy(b);
    return (b && zr_test_foo() == 42) ? 0 : 1;
}
EOF
    cat > "$cc_dir/hb_only.c" <<'EOF'
extern void *hb_buffer_create(void);
extern void hb_buffer_destroy(void *);
int main(void) {
    void *b = hb_buffer_create();
    if (b) hb_buffer_destroy(b);
    return b ? 0 : 1;
}
EOF
    zig_bin=$(command -v zig)
    ZIG="$zig_bin" "$wincc" -c "$cc_dir/main.c" -o "$cc_dir/main.o"
    ZIG="$zig_bin" "$wincc" -c "$cc_dir/hb_only.c" -o "$cc_dir/hb_only.o"

    # Joined -L<dir> + zrowui_harfbuzz.lib + -lfoo (proves -L preserved for libfoo.a)
    ZIG="$zig_bin" "$wincc" "$cc_dir/main.o" -L"$cc_dir/vendor/lib/windows-x64" zrowui_harfbuzz.lib -lfoo -o "$cc_dir/t_joined.exe"
    # Separate -L <dir> + -lzrowui_harfbuzz + -lfoo
    ZIG="$zig_bin" "$wincc" "$cc_dir/main.o" -L "$cc_dir/vendor/lib/windows-x64/" -lzrowui_harfbuzz -lfoo -o "$cc_dir/t_sep.exe"
    # Bare relative lib/windows-x64 (joined and separate) + -lfoo
    (cd "$cc_dir/vendor" && ZIG="$zig_bin" "$wincc" "$cc_dir/main.o" -Llib/windows-x64 -lzrowui_harfbuzz -lfoo -o "$cc_dir/t_rel_joined.exe")
    (cd "$cc_dir/vendor" && ZIG="$zig_bin" "$wincc" "$cc_dir/main.o" -L lib/windows-x64 zrowui_harfbuzz.lib -lfoo -o "$cc_dir/t_rel_sep.exe")
    # Explicit direct path .../lib/windows-x64/zrowui_harfbuzz.lib
    ZIG="$zig_bin" "$wincc" "$cc_dir/hb_only.o" "$cc_dir/vendor/lib/windows-x64/zrowui_harfbuzz.lib" -o "$cc_dir/t_direct.exe"
    # Mixed '/' and '\' separators
    ZIG="$zig_bin" "$wincc" "$cc_dir/hb_only.o" -L"$cc_dir/vendor/lib\\windows-x64" zrowui_harfbuzz.lib -o "$cc_dir/t_mixed_dir.exe"
    ZIG="$zig_bin" "$wincc" "$cc_dir/hb_only.o" "$cc_dir/vendor/lib\\windows-x64/zrowui_harfbuzz.lib" -o "$cc_dir/t_mixed_path.exe"
    # Case variant (portable across case-insensitive macOS and case-sensitive Linux)
    [ -e "$cc_dir/vendor/LIB" ] || ln -s lib "$cc_dir/vendor/LIB"
    ZIG="$zig_bin" "$wincc" "$cc_dir/hb_only.o" -L"$cc_dir/vendor/LIB/Windows-X64" -lzrowui_harfbuzz -o "$cc_dir/t_case_dir.exe"
    ZIG="$zig_bin" "$wincc" "$cc_dir/hb_only.o" "$cc_dir/vendor/LIB/Windows-X64/ZRowUI_HarfBuzz.LIB" -o "$cc_dir/t_case_path.exe"
    # Already pointing at windows-x64-gnu must not double-rewrite
    ZIG="$zig_bin" "$wincc" "$cc_dir/hb_only.o" -L"$cc_dir/vendor/lib/windows-x64-gnu" -lzrowui_harfbuzz -o "$cc_dir/t_gnu_direct.exe"
    # -Xclang -header-include-file bounds handling (complete 4-arg form + truncated trailing form)
    ZIG="$zig_bin" "$wincc" "$cc_dir/hb_only.o" -L"$cc_dir/vendor/lib/windows-x64" -lzrowui_harfbuzz -Xclang -header-include-file -Xclang dummy.pch -o "$cc_dir/t_xclang4.exe"
    ZIG="$zig_bin" "$wincc" "$cc_dir/hb_only.o" -L"$cc_dir/vendor/lib/windows-x64" -lzrowui_harfbuzz -o "$cc_dir/t_xclang_trunc.exe" -Xclang -header-include-file
    # Confirm every linked output is a valid PE32+ executable
    for exe in "$cc_dir"/t_*.exe; do
        file "$exe" | grep -q "PE32+" || { echo "FAIL: $exe is not PE32+" >&2; exit 1; }
    done
    # Confirm truncated -Xclang followed by a real flag does not swallow the unrelated arg
    ZIG="$zig_bin" "$wincc" "$cc_dir/main.o" -L"$cc_dir/vendor/lib/windows-x64" zrowui_harfbuzz.lib -Xclang -header-include-file -lfoo -o "$cc_dir/t_xclang_noswallow.exe"
    file "$cc_dir/t_xclang_noswallow.exe" | grep -q "PE32+" || { echo "FAIL: t_xclang_noswallow.exe is not PE32+" >&2; exit 1; }
    # Confirm option operand -o <dir>/lib/windows-x64/zrowui_harfbuzz.lib is never redirected onto the sibling -gnu archive
    mkdir -p "$cc_dir/out_guard/lib/windows-x64" "$cc_dir/out_guard/lib/windows-x64-gnu"
    cp "$hb_gnu" "$cc_dir/out_guard/lib/windows-x64-gnu/libzrowui_harfbuzz.a"
    out_target="$cc_dir/out_guard/lib/windows-x64/zrowui_harfbuzz.lib"
    ZIG="$zig_bin" "$wincc" "$cc_dir/hb_only.o" -L"$cc_dir/vendor/lib/windows-x64" -lzrowui_harfbuzz -o "$out_target"
    file "$out_target" | grep -q "PE32+" || { echo "FAIL: -o operand $out_target was not written as PE32+" >&2; exit 1; }
    cmp -s "$hb_gnu" "$cc_dir/out_guard/lib/windows-x64-gnu/libzrowui_harfbuzz.a" || { echo "FAIL: sibling -gnu archive was modified by -o rewrite" >&2; exit 1; }
    echo "  passed 14 wincc regression link checks (PE32+)"
}

if [ "$RUN_C" = "1" ]; then
    # The bytecode made on Windows belongs to the shaders of now.
    PYTHONDONTWRITEBYTECODE=1 python3 tools/gen_hlsl_shaders_c.py --check
    (check_c_arch x64 x86_64-windows-gnu) >"$TMP/x64.log" 2>&1 & x64=$!
    (check_c_arch arm64 aarch64-windows-gnu) >"$TMP/arm64.log" 2>&1 & arm64=$!
    bad=0
    wait $x64 || bad=1
    wait $arm64 || bad=1
    cat "$TMP/x64.log" "$TMP/arm64.log"
    [ "$bad" = 0 ] || exit 1
    check_win_cc
fi

if [ "$RUN_IR" = "1" ]; then
    check_ir_target windows-x64
    check_ir_target windows-arm64
fi

echo "PASS: Windows x86_64 and arm64 verification complete."
