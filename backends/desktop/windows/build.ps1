# Build the Fusion desktop shell (Windows/Win32 + Vulkan)
# natively on Windows with MinGW-w64 g++.
#
#   powershell -ExecutionPolicy Bypass -File `
#     backends\desktop\windows\build.ps1 [output-exe]
#
# Why MinGW and not MSVC: the XPhage compiler's generated
# C++ uses GNU __asm__ symbol aliases for the xprt extern
# bridge, which MSVC rejects (error C3646) -- the XPhage
# Windows toolchain itself is x86_64-pc-windows-gnu, so
# g++ is the native compiler for generated TUs. Needs:
# MinGW-w64 g++ on PATH (MSYS2 mingw64, or choco install
# mingw), the XPhage compiler ($env:XPHAGE, else xphage on
# PATH), its xprt runtime ($env:XPHAGE_REPO / $env:XPHAGE_HOME
# / ~\.xphage toolchains; when only the installed
# toolchain's MSVC-ABI libxprt.a exists, the matching
# release xprt.c is downloaded), and Vulkan headers
# (headers only: vulkan-1.dll is LoadLibrary()ed at
# runtime). Header search: $env:VULKAN_SDK\Include, else
# $env:VULKAN_HEADERS.
$ErrorActionPreference = "Stop"
$Dir = Split-Path -Parent $MyInvocation.MyCommand.Path
$Root = (Resolve-Path (Join-Path $Dir "..\..\..")).Path
$Out = if ($args.Count -ge 1) { $args[0] } else {
    Join-Path $Dir "fusion-desktop.exe"
}

$Bin = if ($env:XPHAGE) { $env:XPHAGE } else { "xphage" }
if (-not (Get-Command $Bin -ErrorAction SilentlyContinue)) {
    throw "windows build: XPhage compiler not found (`$env:XPHAGE or PATH)"
}
$Gxx = $null
foreach ($cand in @("x86_64-w64-mingw32-g++", "g++")) {
    if (Get-Command $cand -ErrorAction SilentlyContinue) {
        $Gxx = $cand; break
    }
}
if (-not $Gxx) {
    throw "windows build: MinGW-w64 g++ not found (MSYS2 mingw64 or choco install mingw; MSVC cannot compile the generated TU's GNU __asm__ aliases)"
}

# xprt runtime source. The installed Windows toolchain
# ships libxprt.a only, but that archive is MSVC-ABI
# (stat64i32) and does not link under MinGW -- so when no
# xprt.c is on disk, the matching release's xprt.c/xprt.h
# are downloaded from the XPhage repo (below).
$Xprt = $null
$candidates = @()
if ($env:XPHAGE_REPO) {
    $candidates += (Join-Path $env:XPHAGE_REPO "xprt\xprt.c")
}
if ($env:XPHAGE_HOME) {
    $candidates += (Join-Path $env:XPHAGE_HOME "xprt\xprt.c")
}
$candidates += Get-ChildItem "$HOME\.xphage\toolchains\*\xprt\xprt.c" `
    -ErrorAction SilentlyContinue | ForEach-Object { $_.FullName }
$candidates += Get-ChildItem "$HOME\.xphage\toolchains\*\src\xprt\xprt.c" `
    -ErrorAction SilentlyContinue | ForEach-Object { $_.FullName }
$binDir = Split-Path -Parent (Get-Command $Bin).Source
$candidates += (Join-Path $binDir "..\xprt\xprt.c")
foreach ($cand in $candidates) {
    if ($cand -and (Test-Path $cand)) { $Xprt = $cand; break }
}
# $Xprt may stay $null here: the download fallback inside
# the work-dir block below fetches the matching source.

# Vulkan headers (compile-time only).
$VkInc = $null
$vkCandidates = @()
if ($env:VULKAN_SDK) {
    $vkCandidates += (Join-Path $env:VULKAN_SDK "Include")
}
if ($env:VULKAN_HEADERS) { $vkCandidates += $env:VULKAN_HEADERS }
foreach ($cand in $vkCandidates) {
    if ($cand -and (Test-Path (Join-Path $cand "vulkan\vulkan.h"))) {
        $VkInc = $cand; break
    }
}
if (-not $VkInc) {
    throw "windows build: no Vulkan headers found (set VULKAN_SDK to a LunarG SDK install, or VULKAN_HEADERS to a Vulkan-Headers checkout's include dir)"
}

$Work = Join-Path ([IO.Path]::GetTempPath()) `
    ("fusion-windows-" + [Guid]::NewGuid().ToString("N"))
New-Item -ItemType Directory -Path $Work | Out-Null
try {
    # Engine TU: widgets scene entry + canonical engine list
    # (src/MODULES.md), generated main renamed, shell
    # appended -- the same TU shape as the other shells.
    $modules = @(
        "examples\widgets.xp",
        "src\aeoncorex\fusion\fusion.xp",
        "src\aeoncorex\fusion\font\font.xp",
        "src\aeoncorex\fusion\core\core.xp",
        "src\aeoncorex\fusion\widgets\widgets.xp",
        "src\aeoncorex\fusion\text\text.xp",
        "src\aeoncorex\fusion\layout\layout.xp",
        "src\aeoncorex\fusion\input\input.xp",
        "src\aeoncorex\fusion\animation\animation.xp",
        "src\aeoncorex\fusion\render\render.xp",
        "src\aeoncorex\fusion\resource\resource.xp",
        "src\aeoncorex\fusion\kit\kit.xp",
        "src\aeoncorex\fusion\semantics\semantics.xp",
        "src\aeoncorex\fusion\actions\actions.xp",
        "src\aeoncorex\fusion\editor\editor.xp",
        "src\aeoncorex\fusion\audit\audit.xp",
        "src\aeoncorex\fusion\testing\testing.xp"
    ) | ForEach-Object { Join-Path $Root $_ }
    Push-Location $Work
    & $Bin --emit=cpp @modules | Out-Null
    Pop-Location
    if ($LASTEXITCODE -ne 0) { throw "xphage --emit=cpp failed" }

    $tu = Join-Path $Work "fusion_desktop.cpp"
    $gen = Get-Content (Join-Path $Work "a.out_gen.cpp") -Raw
    $gen = $gen -replace "(?m)^int main\(", "int xp_unused_main("
    $shell = Get-Content (Join-Path $Dir "shell.cpp.inc") -Raw
    Set-Content -Path $tu -Value ($gen + "`n" + $shell) `
        -Encoding utf8

    if (-not $Xprt) {
        $ver = "0.3.4"
        $verOut = & $Bin --version 2>$null | Select-Object -First 1
        if ($verOut -match "v(\d+\.\d+\.\d+)") { $ver = $Matches[1] }
        Write-Host "windows build: no xprt.c on disk; downloading xprt source v$ver from xphage-lang/XPhage"
        foreach ($file in @("xprt.c", "xprt.h")) {
            Invoke-WebRequest -UseBasicParsing `
                -Uri "https://raw.githubusercontent.com/xphage-lang/XPhage/v$ver/xprt/$file" `
                -OutFile (Join-Path $Work $file)
        }
        $Xprt = Join-Path $Work "xprt.c"
    }
    $xprtObj = $Xprt
    if ($Xprt.EndsWith(".c")) {
        $gcc = $Gxx -replace "g\+\+$", "gcc"
        $xprtObj = Join-Path $Work "xprt.o"
        & $gcc -O2 -c $Xprt -o $xprtObj
        if ($LASTEXITCODE -ne 0) { throw "gcc xprt.c failed" }
    }
    # Static libgcc/libstdc++: stock Windows DLLs only.
    # Vulkan is LoadLibrary()ed -- deliberately not linked.
    & $Gxx -O2 -std=c++17 -Wall -Wextra `
        "-I$VkInc" "-I$Root" $tu $xprtObj -o $Out `
        -static-libgcc -static-libstdc++ `
        -luser32 -lgdi32 -limm32 -ld2d1 -ldwrite `
        -lwindowscodecs -lole32 -lws2_32 -lucrt -lm
    if ($LASTEXITCODE -ne 0) { throw "g++ failed" }
    Write-Host "built $Out"
} finally {
    Remove-Item -Recurse -Force $Work -ErrorAction SilentlyContinue
}
