<#
.SYNOPSIS
    Build, smoke-verify, and archive Windows x64 release artifacts for zrowui.
.DESCRIPTION
    Run inside a Visual Studio 2022 Developer PowerShell with LLVM clang/clang++/lld-link/llvm-lib and Blood 0.0.29+.
    Produces in OutDir:
      - zrowui-windows-x86_64.zip + .sha256
      - libzrowui-windows-x86_64.zip + .sha256
      - zrowui-harfbuzz-windows-x64.zip + .sha256
#>
param(
    [Parameter(Mandatory = $true)]
    [string]$OutDir,
    [switch]$SkipHarfbuzz
)

$ErrorActionPreference = "Stop"

$RepoRoot = Split-Path -Parent $PSScriptRoot
Push-Location $RepoRoot
try {
    $env:BLOOD_CPU = "generic"
    New-Item -ItemType Directory -Force -Path $OutDir | Out-Null
    $OutAbs = (Resolve-Path $OutDir).Path
    $Stage = Join-Path ([System.IO.Path]::GetTempPath()) ("zrowui-win-rel-" + [guid]::NewGuid().ToString("N"))
    New-Item -ItemType Directory -Force -Path $Stage | Out-Null

    function Write-Sha256File([string]$FilePath) {
        $name = [System.IO.Path]::GetFileName($FilePath)
        $hash = (Get-FileHash -Path $FilePath -Algorithm SHA256).Hash.ToLowerInvariant()
        Set-Content -Path "$FilePath.sha256" -Value "$hash  $name" -Encoding Ascii -NoNewline
        Add-Content -Path "$FilePath.sha256" -Value "`n" -NoNewline
    }

    try {
        # 1. CLI: zrowui.exe
        $cliDir = Join-Path $Stage "cli"
        New-Item -ItemType Directory -Force -Path $cliDir | Out-Null
        $cliExe = Join-Path $cliDir "zrowui.exe"
        Write-Host "--- Building zrowui.exe (windows-x64 release) ---"
        & blood build app/zrowui_cli --target windows-x64 --release -o $cliExe
        if ($LASTEXITCODE -ne 0) { throw "zrowui.exe build failed with exit code $LASTEXITCODE" }
        & $cliExe --version
        if ($LASTEXITCODE -ne 0) { throw "zrowui.exe --version failed with exit code $LASTEXITCODE" }
        & $cliExe llms > $null
        if ($LASTEXITCODE -ne 0) { throw "zrowui.exe llms failed with exit code $LASTEXITCODE" }
        Copy-Item "THIRD-PARTY-NOTICES.md" $cliDir
        $cliZip = Join-Path $OutAbs "zrowui-windows-x86_64.zip"
        if (Test-Path $cliZip) { Remove-Item $cliZip -Force }
        Compress-Archive -Path (Join-Path $cliDir "*") -DestinationPath $cliZip -Force
        Write-Sha256File $cliZip

        # 2. C ABI library: zrowui.dll + zrowui.h (+ import lib if emitted)
        $libDir = Join-Path $Stage "lib"
        New-Item -ItemType Directory -Force -Path $libDir | Out-Null
        $dllPath = Join-Path $libDir "zrowui.dll"
        $hdrPath = Join-Path $libDir "zrowui.h"
        Write-Host "--- Building zrowui.dll (pkg/root_abi windows-x64 release) ---"
        & blood build pkg/root_abi --target windows-x64 --emit cdylib --rt-prefix zrowui_brt --emit-header $hdrPath --release -o $dllPath
        if ($LASTEXITCODE -ne 0) { throw "zrowui.dll build failed with exit code $LASTEXITCODE" }
        if (-not (Test-Path $hdrPath)) { throw "Expected emitted header missing: $hdrPath" }

        Write-Host "--- Probing zrowui.dll ABI hash & domain count ---"
        $probePy = @"
import ctypes, sys
lib = ctypes.CDLL(sys.argv[1])
lib.zrowui_abi_hash.restype = ctypes.c_uint32
lib.zrowui_abi_domain_count.restype = ctypes.c_uint32
h = lib.zrowui_abi_hash()
c = lib.zrowui_abi_domain_count()
print(f"zrowui.dll probe: abi_hash=0x{h:08x} domain_count={c}")
assert h == 0x9dd9a725, f"unexpected abi_hash: 0x{h:08x}"
assert c == 18, f"unexpected domain_count: {c}"
"@
        $probeFile = Join-Path $Stage "probe_dll.py"
        Set-Content -Path $probeFile -Value $probePy -Encoding UTF8
        & python $probeFile $dllPath
        if ($LASTEXITCODE -ne 0) { throw "zrowui.dll smoke probe failed with exit code $LASTEXITCODE" }

        Copy-Item "THIRD-PARTY-NOTICES.md" $libDir
        $libZip = Join-Path $OutAbs "libzrowui-windows-x86_64.zip"
        if (Test-Path $libZip) { Remove-Item $libZip -Force }
        Compress-Archive -Path (Join-Path $libDir "*") -DestinationPath $libZip -Force
        Write-Sha256File $libZip

        # 3. Prebuilt HarfBuzz static lib for Windows x64
        if (-not $SkipHarfbuzz) {
            $hbDir = Join-Path $Stage "harfbuzz"
            New-Item -ItemType Directory -Force -Path $hbDir | Out-Null
            $hbLib = Join-Path $hbDir "zrowui_harfbuzz.lib"
            $bash = (Get-Command bash.exe -ErrorAction SilentlyContinue)
            if (-not $bash) {
                $gitBash = "C:\Program Files\Git\bin\bash.exe"
                if (-not (Test-Path $gitBash)) { throw "bash.exe not found for tools/build_harfbuzz.sh" }
                $bash = Get-Command $gitBash
            }
            Write-Host "--- Building zrowui_harfbuzz.lib (windows-x64) ---"
            $hbLibPosix = ($hbLib -replace '\\', '/')
            & $bash.Source tools/build_harfbuzz.sh --target windows-x64 --out $hbLibPosix
            if ($LASTEXITCODE -ne 0) { throw "build_harfbuzz.sh failed with exit code $LASTEXITCODE" }
            if (-not (Test-Path $hbLib)) { throw "Expected HarfBuzz lib missing: $hbLib" }
            Copy-Item "THIRD-PARTY-NOTICES.md" $hbDir
            Copy-Item "pkg\text_engine\c\harfbuzz\COPYING" (Join-Path $hbDir "HARFBUZZ-COPYING")
            $hbZip = Join-Path $OutAbs "zrowui-harfbuzz-windows-x64.zip"
            if (Test-Path $hbZip) { Remove-Item $hbZip -Force }
            Compress-Archive -Path (Join-Path $hbDir "*") -DestinationPath $hbZip -Force
            Write-Sha256File $hbZip
        }

        Write-Host "PASS: Windows release artifacts written to $OutAbs"
    } finally {
        Remove-Item -Path $Stage -Recurse -Force -ErrorAction SilentlyContinue
    }
} finally {
    Pop-Location
}
