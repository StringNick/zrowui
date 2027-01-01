<#
.SYNOPSIS
    Native Windows x64 / arm64 build & verification script for zrowui.
.DESCRIPTION
    Run inside a Visual Studio Developer PowerShell (x64 or ARM64 Build Tools + Windows SDK + Clang 16+ + lld-link + Blood 0.0.29+).
    Compiles zrowui.dll (C ABI 0x9dd9a725) and all demo/CLI binaries, and runs native tests.
.EXAMPLE
    .\tools\build_windows_ci.ps1 -Arch x64
    .\tools\build_windows_ci.ps1 -Arch arm64 -SkipTests
#>
param(
    [ValidateSet("x64", "arm64")]
    [string]$Arch = "x64",
    [switch]$Release,
    [switch]$SkipTests,
    [switch]$SkipDemos
)

$ErrorActionPreference = "Stop"

$RepoRoot = Split-Path -Parent $PSScriptRoot
Push-Location $RepoRoot
try {
    $BloodTarget = if ($Arch -eq "x64") { "windows-x64" } else { "windows-arm64" }
    $OutDir = Join-Path $RepoRoot "target\windows-$Arch"
    New-Item -ItemType Directory -Force -Path $OutDir | Out-Null

    Write-Host "=== zrowui Windows build ($BloodTarget) ==="

    # 1. Blood workspace check
    Write-Host "--- blood check ---"
    & blood check
    if ($LASTEXITCODE -ne 0) { throw "blood check failed" }

    # 2. Build native Windows binaries & C ABI DLL
    # Keep [string[]] typed and pass without @splat (PowerShell unwraps 1-element arrays from `if`).
    [string[]]$BuildFlags = if ($Release) { @("--release", "--opt", "3", "--lto", "thin") } else { @("--dev") }

    Write-Host "--- Building zrowui.dll (pkg/root_abi cdylib) ---"
    & blood build pkg/root_abi --target $BloodTarget --emit cdylib --rt-prefix zrowui_brt $BuildFlags -o (Join-Path $OutDir "zrowui.dll")
    if ($LASTEXITCODE -ne 0) { throw "zrowui.dll build failed" }

    $apps = if ($SkipDemos) { @("zrowui_cli") } else { @("counter_demo", "jobs_demo", "gallery_demo", "bench_demo", "zrowui_cli") }
    foreach ($app in $apps) {
        Write-Host "--- Building $app.exe ($BloodTarget) ---"
        & blood build "app/$app" --target $BloodTarget $BuildFlags -o (Join-Path $OutDir "$app.exe")
        if ($LASTEXITCODE -ne 0) { throw "$app.exe build failed" }
    }

    # 3. Run native tests (when host arch matches target arch)
    if (-not $SkipTests) {
        Write-Host "--- Running Blood tests on Windows ($Arch) ---"
        # Run the 12 non-terminal packages without -k filters (avoids Windows 32 KiB CreateProcess limit).
        $mainPkgs = @(
            "pkg/abi", "pkg/ffi_shims", "pkg/gpu_core", "pkg/gpu_d3d12", "pkg/gpu_vulkan",
            "pkg/window", "pkg/services", "pkg/text_engine", "pkg/render", "pkg/mobile",
            "pkg/platform_windows", "pkg/zrowui_ui", "pkg/root_abi", "app/zrowui_cli",
            "app/guide_examples"
        )
        & blood test $mainPkgs
        if ($LASTEXITCODE -ne 0) { throw "blood test failed (core packages)" }

        # POSIX /bin/sh PTY tests cannot run on native Windows; filter only pkg/terminal.
        $posixSkip = [System.Collections.Generic.HashSet[string]]::new([string[]]@(
            "zrowui_terminal.end-to-end: live /bin/sh PTY -> vt.Terminal -> PaintSink via FakeHost + attachment_text",
            "zrowui_terminal.live /bin/sh PTY: OSC 52;? clipboard reply, CMD_KILL, and CMD_CLOSE + Exit event",
            "zrowui_terminal.live /bin/sh PTY: createPty, write, non-blocking drain into vt, resize, clearScreen, io_ready, close",
            "zrowui_terminal.regression: pty_write_nonblock returns Again on EAGAIN and preserves IoSession queue"
        ))
        $listed = & blood test pkg/terminal --list
        if ($LASTEXITCODE -ne 0) { throw "blood test pkg/terminal --list failed" }
        $selected = [System.Collections.Generic.List[string]]::new()
        $skipped = [System.Collections.Generic.List[string]]::new()
        foreach ($line in $listed) {
            if ($line -match '^(.+?)\s+\(depth \d+, [^)]+\)\s*$') {
                $name = $Matches[1]
                if ($posixSkip.Contains($name)) {
                    $skipped.Add($name)
                } else {
                    $selected.Add($name)
                }
            }
        }
        if ($selected.Count -eq 0) { throw "No pkg/terminal tests selected after filtering" }
        foreach ($name in $skipped) {
            Write-Host "WARNING: Skipping POSIX /bin/sh PTY test on Windows: $name"
        }
        Write-Host "Running $($selected.Count) pkg/terminal tests ($($skipped.Count) POSIX-only skipped)"
        $testArgs = [System.Collections.Generic.List[string]]::new()
        $testArgs.Add("test")
        $testArgs.Add("pkg/terminal")
        $testArgs.Add("--exact")
        foreach ($name in $selected) {
            $testArgs.Add("-k")
            $testArgs.Add($name)
        }
        & blood $testArgs
        if ($LASTEXITCODE -ne 0) { throw "blood test failed (pkg/terminal)" }
    }

    Write-Host "PASS: Windows $Arch build complete -> $OutDir"
} finally {
    Pop-Location
}
