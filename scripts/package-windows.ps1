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
    resolves remaining MinGW/Assimp runtime DLL dependencies with objdump, and
    creates a portable ZIP named RecoilModelEditor-v<version>-windows-<arch>.zip.
    The automated test suite currently uses a POSIX test harness and is
    built/run on Linux only, so RME_BUILD_TESTS is disabled in the Windows
    package build. The ZIP includes QUICKSTART.md, THIRD_PARTY_NOTICES.md,
    README.md, README.ru.md (when present), docs/*.md and the Windows packaging
    notes.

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

function Copy-ToolchainDependencies([string]$StageRootDir, [string]$ToolchainBin) {
    if ([string]::IsNullOrWhiteSpace($ToolchainBin)) { return }
    $objdumpCmd = Get-Command "objdump" -ErrorAction SilentlyContinue
    $objdumpPath = $null
    if ($objdumpCmd) {
        $objdumpPath = $objdumpCmd.Source
    } else {
        $candidate = Join-Path $ToolchainBin "objdump.exe"
        if (Test-Path -LiteralPath $candidate -PathType Leaf) {
            $objdumpPath = $candidate
        }
    }
    if (-not $objdumpPath) {
        Write-Warning "objdump was not found; skipping recursive DLL dependency scan."
        return
    }

    $stageBin = Join-Path $StageRootDir "bin"
    $queue = New-Object System.Collections.Queue
    Get-ChildItem -LiteralPath $StageRootDir -Recurse -File | Where-Object {
        $_.Extension -ieq ".exe" -or $_.Extension -ieq ".dll"
    } | ForEach-Object { $queue.Enqueue($_.FullName) }

    $seen = @{}
    while ($queue.Count -gt 0) {
        $file = $queue.Dequeue()
        if ($seen.ContainsKey($file)) { continue }
        $seen[$file] = $true
        $imports = $null
        try {
            $imports = & $objdumpPath -p $file 2>$null
        } catch {
            continue
        }
        if ($LASTEXITCODE -ne 0) { continue }
        foreach ($line in @($imports)) {
            if ($line -match '^\s*DLL Name:\s*(.+?)\s*$') {
                $dll = $Matches[1]
                $dest = Join-Path $stageBin $dll
                if (Test-Path -LiteralPath $dest -PathType Leaf) { continue }
                $source = Join-Path $ToolchainBin $dll
                if (Test-Path -LiteralPath $source -PathType Leaf) {
                    Copy-Item -Force -LiteralPath $source -Destination $dest
                    $queue.Enqueue($dest)
                }
            }
        }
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
if (-not $Version.StartsWith("v")) {
    $Version = "v$Version"
}
if ($Version -notmatch '^v[0-9]+\.[0-9]+\.[0-9]+$') {
    throw "Version '$Version' must match vMAJOR.MINOR.PATCH (or MAJOR.MINOR.PATCH)."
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
$PkgName = "RecoilModelEditor-$Version-windows-$Arch"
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

# Resolve remaining runtime DLL imports (Assimp -> minizip/zlib, Qt, MinGW)
# from the same MSYS2 toolchain prefix so the portable package is self-contained.
$CMakeCmd = Get-Command "cmake" -ErrorAction SilentlyContinue
if ($CMakeCmd) {
    $ToolchainBin = Split-Path -Parent $CMakeCmd.Source
    Write-Host "==> Bundling remaining runtime DLL dependencies from $ToolchainBin"
    Copy-ToolchainDependencies $StageRoot $ToolchainBin
}

$QuickStart = Join-Path $RootDir "packaging/QUICKSTART.md"
$Notices = Join-Path $RootDir "THIRD_PARTY_NOTICES.md"
foreach ($requiredFile in @($QuickStart, $Notices)) {
    if (-not (Test-Path -LiteralPath $requiredFile -PathType Leaf)) {
        throw "Required packaging file is missing: $requiredFile"
    }
}
Copy-Item -Force -LiteralPath $QuickStart -Destination (Join-Path $StageRoot "QUICKSTART.md")
Copy-Item -Force -LiteralPath $Notices -Destination (Join-Path $StageRoot "THIRD_PARTY_NOTICES.md")
foreach ($doc in @("README.md", "README.ru.md")) {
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

foreach ($required in @(
    (Join-Path $StageRoot "bin/recoil-model-editor.exe"),
    (Join-Path $StageRoot "bin/rmodel.exe"),
    (Join-Path $StageRoot "QUICKSTART.md"),
    (Join-Path $StageRoot "THIRD_PARTY_NOTICES.md")
)) {
    if (-not (Test-Path -LiteralPath $required -PathType Leaf)) {
        throw "Staged package is missing required file: $required"
    }
}

Write-Host "==> Creating archive $ArchivePath"
if (Test-Path $ArchivePath) { Remove-Item -Force -Path $ArchivePath }
Compress-Archive -Path $StageRoot -DestinationPath $ArchivePath -Force

Write-Host "==> Done"
Write-Host "Staged directory: $StageRoot"
Write-Host "Archive:          $ArchivePath"
Write-Host "Run 'windeployqt' or 'cmake --install' notes: see packaging/windows/README.md."
