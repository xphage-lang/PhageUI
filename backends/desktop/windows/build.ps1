# Build the Fusion desktop shell (Windows/Win32 + Vulkan)
# natively with MSVC.
#
#   powershell -ExecutionPolicy Bypass -File `
#     backends\desktop\windows\build.ps1 [output-exe]
#
# Needs: Visual Studio Build Tools (cl.exe on PATH, e.g. a
# Developer PowerShell), the XPhage compiler ($env:XPHAGE,
# else xphage on PATH -- setup-xphage installs the Windows
# build), its xprt runtime source ($env:XPHAGE_REPO /
# $env:XPHAGE_HOME / ~\.xphage toolchains), and Vulkan
# headers (headers only: vulkan-1.dll is LoadLibrary()ed at
# runtime). Header search: $env:VULKAN_SDK\Include, else a
# Vulkan-Headers checkout passed via $env:VULKAN_HEADERS.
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
if (-not (Get-Command cl.exe -ErrorAction SilentlyContinue)) {
    throw "windows build: cl.exe not found (run from a Developer PowerShell)"
}

# xprt runtime: source (xprt.c, Win32-aware) preferred;
# the installed Windows toolchain ships libxprt.a only, so
# the archive is accepted too (the macOS build's contract).
$XprtC = $null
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
    if ($cand -and (Test-Path $cand)) { $XprtC = $cand; break }
}
if (-not $XprtC) {
    $archiveCandidates = @()
    if ($env:XPHAGE_HOME) {
        $archiveCandidates += (Join-Path $env:XPHAGE_HOME "xprt\libxprt.a")
    }
    $archiveCandidates += Get-ChildItem `
        "$HOME\.xphage\toolchains\*\xprt\libxprt.a" `
        -ErrorAction SilentlyContinue |
        ForEach-Object { $_.FullName }
    $archiveCandidates += Get-ChildItem `
        "$HOME\.xphage\toolchains\*\src\xprt\libxprt.a" `
        -ErrorAction SilentlyContinue |
        ForEach-Object { $_.FullName }
    foreach ($cand in $archiveCandidates) {
        if ($cand -and (Test-Path $cand)) { $XprtC = $cand; break }
    }
}
if (-not $XprtC) {
    throw "windows build: no xprt.c or libxprt.a found (looked under `$env:XPHAGE_REPO, `$env:XPHAGE_HOME, ~\.xphage\toolchains and next to the compiler)"
}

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

    # /MT: static CRT, runs on a stock Windows machine.
    # Vulkan is LoadLibrary()ed -- deliberately not linked.
    & cl.exe /nologo /O2 /std:c++17 /EHsc /MT /utf-8 `
        "/I$VkInc" "/I$Root" $tu $XprtC "/Fe:$Out" `
        user32.lib gdi32.lib imm32.lib d2d1.lib dwrite.lib `
        windowscodecs.lib ole32.lib ws2_32.lib
    if ($LASTEXITCODE -ne 0) { throw "cl.exe failed" }
    Write-Host "built $Out"
} finally {
    Remove-Item -Recurse -Force $Work -ErrorAction SilentlyContinue
}
