# SPDX-License-Identifier: GPL-3.0-only
# Runs from a local temporary copy so even an inaccessible checkout is diagnosed.
param(
    [Parameter(Mandatory=$true)][string]$Installer,
    [Parameter(Mandatory=$true)][string]$Package,
    [Parameter(Mandatory=$true)][string]$ServiceRoot,
    [Parameter(Mandatory=$true)][string]$ResultFile
)
$ErrorActionPreference = 'Stop'
[IO.File]::WriteAllText($ResultFile,'{"success":false,"phase":"elevated-launcher-started"}')
try {
    if (-not [Environment]::Is64BitProcess) { throw 'Elevated installer must use 64-bit PowerShell.' }
    $env:PSModulePath = (Join-Path $PSHOME 'Modules') + ';' + $env:PSModulePath
    Import-Module (Join-Path $PSHOME 'Modules\Microsoft.PowerShell.Utility\Microsoft.PowerShell.Utility.psd1') -Force
    & $Installer -Package $Package -ServiceRoot $ServiceRoot -ResultFile $ResultFile -Elevated
} catch {
    [IO.File]::WriteAllText(($ResultFile + '.error.txt'),$_.Exception.ToString())
    [IO.File]::WriteAllText($ResultFile,'{"success":false,"phase":"elevated-launcher-error","error":"See the adjacent .error.txt file"}')
    exit 1
}
