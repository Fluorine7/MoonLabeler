# SPDX-License-Identifier: GPL-3.0-or-later
#Requires -Version 7.0
# Run in PowerShell with MSVC, CMake, Ninja and a bootstrapped vcpkg installation.
[CmdletBinding()]
param(
    [string]$VcpkgRoot = $env:VCPKG_ROOT,
    [string]$BuildDir = $env:MOON_BUILD_DIR
)
$ErrorActionPreference = 'Stop'
$root = $PSScriptRoot
if (-not $BuildDir) { $BuildDir = Join-Path $root 'build\native-windows' }
if (-not $VcpkgRoot) { $VcpkgRoot = $env:VCPKG_INSTALLATION_ROOT }
if (-not $VcpkgRoot) {
    $vcpkg = Get-Command vcpkg.exe -ErrorAction SilentlyContinue
    if ($vcpkg) { $VcpkgRoot = Split-Path $vcpkg.Source -Parent }
}
if (-not $VcpkgRoot) { throw 'Set VCPKG_ROOT or specify -VcpkgRoot.' }
$toolchain = Join-Path $VcpkgRoot 'scripts\buildsystems\vcpkg.cmake'
if (-not (Test-Path -LiteralPath $toolchain)) { throw "Missing vcpkg toolchain: $toolchain" }
# The application and host tools only use Release. Preserve support for
# vcpkg installations predating the dedicated dynamic Release triplet.
$triplet = 'x64-windows'
if (Test-Path -LiteralPath (Join-Path $VcpkgRoot 'triplets\x64-windows-release.cmake')) {
    $triplet = 'x64-windows-release'
}
if ($env:VSCMD_ARG_TGT_ARCH -ne 'x64') {
    $vswhere = Join-Path "${env:ProgramFiles(x86)}" 'Microsoft Visual Studio\Installer\vswhere.exe'
    $vs = & $vswhere -latest -products '*' -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
    if (-not $vs) { throw 'Install Visual Studio Desktop development with C++ (MSVC x64).' }
    Import-Module (Join-Path $vs 'Common7\Tools\Microsoft.VisualStudio.DevShell.dll')
    Enter-VsDevShell -VsInstallPath $vs -SkipAutomaticLocation -DevCmdArguments '-arch=x64 -host_arch=x64'
}
$env:VCPKG_ROOT = $VcpkgRoot
if (-not $env:CMAKE_BUILD_PARALLEL_LEVEL) { $env:CMAKE_BUILD_PARALLEL_LEVEL = '4' }
if (-not $env:VCPKG_MAX_CONCURRENCY) { $env:VCPKG_MAX_CONCURRENCY = $env:CMAKE_BUILD_PARALLEL_LEVEL }
$dist = Join-Path $root 'dist'
$output = Join-Path $dist 'native-windows'
function Invoke-MoonBuildStep([string]$Program, [string[]]$Arguments) {
    & $Program @Arguments
    if ($LASTEXITCODE -ne 0) { throw "$Program failed (exit $LASTEXITCODE)." }
}
Invoke-MoonBuildStep 'cmake' @(
    '-S', $root, '-B', $BuildDir, '-G', 'Ninja', '-DCMAKE_BUILD_TYPE=Release',
    "-DCMAKE_TOOLCHAIN_FILE=$toolchain", "-DVCPKG_TARGET_TRIPLET=$triplet", "-DVCPKG_HOST_TRIPLET=$triplet",
    '-DCMAKE_POLICY_VERSION_MINIMUM=3.5', '-DBUILD_TESTING=ON'
)
Invoke-MoonBuildStep 'cmake' @('--build', $BuildDir)
Invoke-MoonBuildStep 'ctest' @('--test-dir', $BuildDir, '--output-on-failure')
$version = (Get-Item -LiteralPath (Join-Path $BuildDir 'bin\MoonLabeler.exe')).VersionInfo.ProductVersion
if ($version -notmatch '^\d+\.\d+\.\d+$') { throw "Invalid Windows product version: $version" }
$archive = Join-Path $dist "MoonLabeler-$version-windows-x64.zip"

# Only discard files that have replacements. Leave unrelated contents and links
# in the saved directory, away from both the active DLL search path and the ZIP.
function Remove-ReplacedMoonFiles([IO.DirectoryInfo]$Old, [string]$New) {
    foreach ($item in $Old.GetFileSystemInfos()) {
        if ($item.Attributes -band [IO.FileAttributes]::ReparsePoint) { continue }
        $replacement = [IO.Path]::Combine($New, $item.Name)
        if ($item -is [IO.DirectoryInfo]) {
            if ([IO.Directory]::Exists($replacement)) { Remove-ReplacedMoonFiles $item $replacement }
        } elseif ([IO.File]::Exists($replacement)) { $item.Delete() }
    }
    if ($Old.GetFileSystemInfos().Length -eq 0) { $Old.Delete() }
}

foreach ($path in $dist, $output, $archive) {
    if ((Test-Path -LiteralPath $path) -and ([IO.File]::GetAttributes($path) -band [IO.FileAttributes]::ReparsePoint)) {
        throw "Refusing to replace a linked path: $path"
    }
}
$id = [IO.Path]::GetRandomFileName()
$stage = Join-Path $dist $id
$candidate = Join-Path $stage 'app'
$zip = Join-Path $stage 'app.zip'
$saved = Join-Path $dist "native-windows.saved-$id"
$null = [IO.Directory]::CreateDirectory($dist)
$null = New-Item -ItemType Directory -Path $stage
try {
    Invoke-MoonBuildStep 'cmake' @('--install', $BuildDir, '--prefix', $candidate)
    $exe = Join-Path $candidate 'bin\MoonLabeler.exe'
    $python = Get-ChildItem -LiteralPath $candidate -Recurse -Force -File |
        Where-Object { $_.Name -match '^(python|pyside|shiboken).*?\.(dll|pyd|exe|zip)$|\.(py|pyc|pyd)$' }
    if ($python) { throw "Unexpected Python files: $python" }
    $start = [System.Diagnostics.ProcessStartInfo]::new($exe, '--check')
    $start.UseShellExecute = $false
    $start.WorkingDirectory = $candidate
    $start.EnvironmentVariables['QT_QPA_PLATFORM'] = 'offscreen'
    foreach ($key in 'QT_PLUGIN_PATH', 'QT_QPA_PLATFORM_PLUGIN_PATH', 'MOONLABELER_DATA') {
        $start.EnvironmentVariables.Remove($key)
    }
    $start.EnvironmentVariables['PATH'] = "$env:SystemRoot\System32;$env:SystemRoot"
    $process = [System.Diagnostics.Process]::Start($start)
    try {
        if (-not $process.WaitForExit(60000)) {
            $process.Kill()
            $process.WaitForExit()
            throw 'Packaged application did not finish its startup check.'
        }
        if ($process.ExitCode -ne 0) { throw "Packaged application check failed (exit $($process.ExitCode))." }
    } finally { $process.Dispose() }
    [IO.Compression.ZipFile]::CreateFromDirectory($candidate, $zip)

    # Stage on the same volume. Roll the folder back if replacing the ZIP fails.
    $hadOutput = [IO.Directory]::Exists($output)
    $installed = $false
    if ($hadOutput) { [IO.Directory]::Move($output, $saved) }
    try {
        [IO.Directory]::Move($candidate, $output)
        $installed = $true
        [IO.File]::Move($zip, $archive, $true)
    } catch {
        if ($installed) { [IO.Directory]::Move($output, $candidate) }
        if ($hadOutput) { [IO.Directory]::Move($saved, $output) }
        throw
    }
    if ($hadOutput) {
        try { Remove-ReplacedMoonFiles ([IO.DirectoryInfo]::new($saved)) $output }
        catch { Write-Warning "Could not finish cleaning the previous package: $_" }
        if ([IO.Directory]::Exists($saved)) { Write-Warning "Preserved additional files in $saved" }
    }
} finally {
    [IO.Directory]::Delete($stage, $true)
}
Write-Output "Built $archive"
