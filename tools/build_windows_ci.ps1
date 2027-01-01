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
        & blood test pkg/abi pkg/ffi_shims pkg/gpu_core pkg/gpu_d3d12 pkg/gpu_vulkan pkg/window pkg/services pkg/text_engine pkg/terminal pkg/mobile pkg/platform_windows pkg/zrowui_ui pkg/root_abi
        if ($LASTEXITCODE -ne 0) { throw "blood test failed" }
    }

    Write-Host "PASS: Windows $Arch build complete -> $OutDir"
} finally {
    Pop-Location
}
