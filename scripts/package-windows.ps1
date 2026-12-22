<#
.SYNOPSIS
    Best-effort Windows build and portable ZIP packaging for Recoil Model Editor.

.DESCRIPTION
    Designed to be run from an MSYS2 MINGW64 (or UCRT64) shell environment where
    gcc, cmake, ninja, windeployqt and the MinGW-w64 Qt6/Assimp/GLM/
    nlohmann-json/zlib packages are on PATH. See packaging/windows/README.md.

    The script configures a Release build with the GUI and CLI enabled, builds
    it, installs into a staging directory with `cmake --install --prefix`,
    deploys Qt runtime DLLs next to recoil-model-editor.exe using windeployqt,
    and creates a portable ZIP. The automated test suite currently uses a POSIX
    test harness and is built/run on Linux only, so RME_BUILD_TESTS is disabled
    in the Windows package build. The ZIP includes README.md, README.ru.md and
    THIRD_PARTY_NOTICES.md (when present in the repo), docs/*.md and the Windows
    packaging notes.

    This script was authored on Linux and has NOT been executed in this
    environment. It does not create an MSI/NSIS installer, does not bundle
    MinGW runtime DLLs explicitly beyond windeployqt's output, and does not sign
    binaries.

.PARAMETER BuildDir
    CMake build directory (default: <repo>/build-windows).

.PARAMETER DistDir
    Output directory for staging and ZIP archive (default: <repo>/dist).

.PARAMETER BuildType
    CMake build type (default: Release).

.PARAMETER Version
    Package version (default: parsed from CMakeLists.txt).

.PARAMETER SkipConfigure
    Reuse the existing build tree without re-running cmake configure.

.EXAMPLE
    pwsh -File scripts/package-windows.ps1
#>
[CmdletBinding()]
param(
    [string]$BuildDir = "",
    [string]$DistDir = "",
    [string]$BuildType = "Release",
    [string]$Version = "",
    [switch]$SkipConfigure
)

Set-StrictMode -Version Latest
$ErrorActionPreference = "Stop"

$ScriptDir = Split-Path -Parent $MyInvocation.MyCommand.Path
$RootDir = (Resolve-Path (Join-Path $ScriptDir "..")).Path

if ([string]::IsNullOrWhiteSpace($BuildDir)) { $BuildDir = Join-Path $RootDir "build-windows" }
if ([string]::IsNullOrWhiteSpace($DistDir)) { $DistDir = Join-Path $RootDir "dist" }

function Require-Command([string]$Name) {
    if (-not (Get-Command $Name -ErrorAction SilentlyContinue)) {
        throw "Required command '$Name' was not found in PATH. Run this script from an MSYS2 MINGW64/UCRT64 environment (see packaging/windows/README.md)."
    }
}

function Copy-OptionalFile([string]$Source, [string]$Destination) {
    if (Test-Path -LiteralPath $Source -PathType Leaf) {
        Copy-Item -Force -LiteralPath $Source -Destination $Destination
    }
}

Require-Command "cmake"
Require-Command "ninja"

$Windeployqt = $null
foreach ($candidate in @("windeployqt", "windeployqt6")) {
    $found = Get-Command $candidate -ErrorAction SilentlyContinue
    if ($found) { $Windeployqt = $found.Source; break }
}
if (-not $Windeployqt) {
    throw "Required tool 'windeployqt' (or 'windeployqt6') was not found in PATH. Run this script from an MSYS2 MINGW64/UCRT64 environment (see packaging/windows/README.md)."
}

if ([string]::IsNullOrWhiteSpace($Version)) {
    $cmakeText = Get-Content -Raw -Path (Join-Path $RootDir "CMakeLists.txt")
    if ($cmakeText -match 'project\s*\([^)]*VERSION\s+([0-9]+(?:\.[0-9]+)*)') {
        $Version = $Matches[1]
    } else {
        throw "Could not parse project VERSION from CMakeLists.txt; pass -Version."
    }
}

$ConfigureArgs = @(
    "-S", $RootDir,
    "-B", $BuildDir,
    "-G", "Ninja",
    "-DCMAKE_BUILD_TYPE=$BuildType",
    "-DRME_BUILD_GUI=ON",
    "-DRME_BUILD_CLI=ON",
    "-DRME_BUILD_TESTS=OFF"
)

if (-not $SkipConfigure) {
    Write-Host "==> Configuring $RootDir -> $BuildDir ($BuildType)"
    & cmake @ConfigureArgs
    if ($LASTEXITCODE -ne 0) { throw "cmake configure failed with exit code $LASTEXITCODE" }
} else {
    Write-Host "==> Skipping configure (-SkipConfigure)"
}

Write-Host "==> Building"
& cmake --build $BuildDir --config $BuildType
if ($LASTEXITCODE -ne 0) { throw "cmake build failed with exit code $LASTEXITCODE" }

$Arch = if ($env:MSYSTEM -match 'ARM64') { "arm64" } else { "x86_64" }
$PkgName = "recoil-model-editor-$Version-windows-$Arch"
$StageRoot = Join-Path $DistDir $PkgName
$ArchivePath = Join-Path $DistDir "$PkgName.zip"

if (Test-Path $StageRoot) {
    Write-Host "==> Removing previous staging directory $StageRoot"
    Remove-Item -Recurse -Force -Path $StageRoot
}
New-Item -ItemType Directory -Force -Path $DistDir | Out-Null
New-Item -ItemType Directory -Force -Path $StageRoot | Out-Null

Write-Host "==> Installing staged files"
& cmake --install $BuildDir --config $BuildType --prefix $StageRoot
if ($LASTEXITCODE -ne 0) { throw "cmake --install failed with exit code $LASTEXITCODE" }

$GuiExe = Join-Path $StageRoot "bin/recoil-model-editor.exe"
$CliExe = Join-Path $StageRoot "bin/rmodel.exe"
if (-not (Test-Path $GuiExe)) { throw "GUI binary was not installed at $GuiExe" }
if (-not (Test-Path $CliExe)) { throw "CLI binary was not installed at $CliExe" }

function Find-OnPath([string]$FileName) {
    foreach ($dir in ($env:PATH -split ';')) {
        if ([string]::IsNullOrWhiteSpace($dir)) { continue }
        $candidate = Join-Path $dir $FileName
        if (Test-Path -LiteralPath $candidate -PathType Leaf) { return $candidate }
    }
    return $null
}

Write-Host "==> Deploying Qt runtime with $(Split-Path -Leaf $Windeployqt)"
& $Windeployqt --release --no-translations --dir (Join-Path $StageRoot "bin") $GuiExe
if ($LASTEXITCODE -ne 0) { throw "windeployqt failed with exit code $LASTEXITCODE" }

# MinGW runtime DLLs needed by the deployed binaries/Qt libraries (best effort).
foreach ($dll in @("libgcc_s_seh-1.dll", "libstdc++-6.dll", "libwinpthread-1.dll")) {
    $candidate = Find-OnPath $dll
    if (-not $candidate) { continue }
    $target = Join-Path $StageRoot "bin/$dll"
    if (-not (Test-Path -LiteralPath $target)) {
        try { Copy-Item -Force -LiteralPath $candidate -Destination $target } catch { Write-Warning "Could not copy ${dll}: $_" }
    }
}

# Assimp runtime DLL (the CLI rmodel links Assimp; windeployqt does not deploy it).
$assimpFound = $null
foreach ($dir in ($env:PATH -split ';')) {
    if ([string]::IsNullOrWhiteSpace($dir)) { continue }
    if (-not (Test-Path -LiteralPath $dir -PathType Container)) { continue }
    $match = Get-ChildItem -LiteralPath $dir -Filter "libassimp*.dll" -File -ErrorAction SilentlyContinue | Select-Object -First 1
    if ($match) { $assimpFound = $match.FullName; break }
}
if ($assimpFound) {
    $target = Join-Path $StageRoot "bin/$(Split-Path -Leaf $assimpFound)"
    if (-not (Test-Path -LiteralPath $target)) {
        try { Copy-Item -Force -LiteralPath $assimpFound -Destination $target } catch { Write-Warning "Could not copy Assimp DLL: $_" }
    }
} else {
    Write-Warning "libassimp*.dll was not found on PATH; copy the Assimp runtime DLL into the bin directory manually if the CLI fails to start."
}

foreach ($doc in @("README.md", "README.ru.md", "THIRD_PARTY_NOTICES.md")) {
    Copy-OptionalFile (Join-Path $RootDir $doc) $StageRoot
}
$DocsStage = Join-Path $StageRoot "docs"
New-Item -ItemType Directory -Force -Path $DocsStage | Out-Null
if (Test-Path -LiteralPath (Join-Path $RootDir "docs") -PathType Container) {
    Get-ChildItem -Path (Join-Path $RootDir "docs") -Filter "*.md" -File | ForEach-Object {
        Copy-Item -Force $_.FullName $DocsStage
    }
}
Copy-Item -Force (Join-Path $RootDir "packaging/windows/README.md") (Join-Path $StageRoot "WINDOWS_PACKAGING.md")

$BuildInfo = @(
    "Recoil Model Editor $Version",
    "Build type: $BuildType",
    "Built (UTC): $([DateTime]::UtcNow.ToString('yyyy-MM-ddTHH:mm:ssZ'))",
    "MSYSTEM: $($env:MSYSTEM)"
)
Set-Content -Path (Join-Path $StageRoot "BUILD_INFO.txt") -Value $BuildInfo -Encoding UTF8

Write-Host "==> Creating archive $ArchivePath"
if (Test-Path $ArchivePath) { Remove-Item -Force -Path $ArchivePath }
Compress-Archive -Path $StageRoot -DestinationPath $ArchivePath -Force

Write-Host "==> Done"
Write-Host "Staged directory: $StageRoot"
Write-Host "Archive:          $ArchivePath"
Write-Host "Run 'windeployqt' or 'cmake --install' notes: see packaging/windows/README.md."
