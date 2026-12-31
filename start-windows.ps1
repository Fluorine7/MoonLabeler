# SPDX-License-Identifier: GPL-3.0-or-later
$ErrorActionPreference = 'Stop'
$exe = Join-Path $PSScriptRoot 'dist\native-windows\bin\MoonLabeler.exe'
if (-not (Test-Path -LiteralPath $exe -PathType Leaf)) {
    & (Join-Path $PSScriptRoot 'build-windows.ps1')
}
& $exe @args
