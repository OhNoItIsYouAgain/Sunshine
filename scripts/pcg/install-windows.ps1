# SPDX-License-Identifier: GPL-3.0-only
param(
    [Parameter(Mandatory=$true)][string]$Package,
    [string]$ServiceRoot,
    [string]$UserPrefix = (Join-Path $env:LOCALAPPDATA 'ParsecStream'),
    [switch]$Plan,
    [switch]$Elevated,
    [string]$ResultFile
)
$ErrorActionPreference = 'Stop'
if ($PSEdition -eq 'Desktop') {
    $env:PSModulePath = (Join-Path $PSHOME 'Modules') + ';' + $env:PSModulePath
    Import-Module (Join-Path $PSHOME 'Modules\Microsoft.PowerShell.Utility\Microsoft.PowerShell.Utility.psd1') -Force
}
. (Join-Path $PSScriptRoot 'windows-common.ps1')
if (-not [Environment]::Is64BitProcess) { throw 'Use 64-bit PowerShell to update the service.' }
if (-not $ServiceRoot) { $ServiceRoot = Get-StreamServiceRoot }
$ServiceRoot = [IO.Path]::GetFullPath($ServiceRoot)
$Package = [IO.Path]::GetFullPath($Package)
$target = Join-Path $ServiceRoot 'Sunshine'
$config = Join-Path $target 'config'
$manifest = Get-Content -LiteralPath (Join-Path $Package 'pcg-manifest.json') -Raw | ConvertFrom-Json
if ($manifest.schema -ne 1 -or -not $manifest.source.controller_router) { throw 'This is not a PCG controller-router package.' }
if (-not (Test-Path -LiteralPath (Join-Path $config 'sunshine.conf'))) { throw 'Update requires an existing configured Sunshine service.' }
$entries = @($manifest.files)
if (-not ($entries.path -contains 'sunshine.exe') -or -not ($entries.path -contains 'assets/web/index.html')) { throw 'Incomplete Sunshine package.' }
foreach ($entry in $entries) {
    # Never allow package entries to replace configuration, credentials or service tools.
    if ($entry.path -notmatch '^(sunshine\.exe|zlib1\.dll|PCG-build\.json|assets/[^:]+)$' -or $entry.path -match '(^|/)\.\.(/|$)|\\|^/') { throw "Disallowed package entry: $($entry.path)" }
    $source = [IO.Path]::GetFullPath((Join-Path $Package $entry.path))
    $destination = [IO.Path]::GetFullPath((Join-Path $target $entry.path))
    if (-not $source.StartsWith($Package + '\',[StringComparison]::OrdinalIgnoreCase) -or -not $destination.StartsWith($target + '\',[StringComparison]::OrdinalIgnoreCase)) { throw 'Package entry escapes its directory.' }
    if ((Get-FileHash -LiteralPath $source -Algorithm SHA256).Hash -ne $entry.sha256) { throw "Package integrity failed: $($entry.path)" }
}
$service = Get-CimInstance Win32_Service -Filter "Name='SunshineService'"
$expectedHelper = Join-Path $target 'tools\sunshinesvc.exe'
if (-not $service -or $service.PathName.Trim().Trim('"') -ne $expectedHelper) { throw 'Registered SunshineService does not belong to the requested installation.' }
if ($Plan) {
    Write-Output "Update $target from $Package ($($entries.Count) verified files)."
    Write-Output 'Back up all existing configuration and replaced files with restricted access; retain service registration and tools.'
    Write-Output 'Enable pcg_router, restart SunshineService, verify unchanged pairing state and certificate/key; roll back on failure.'
    Write-Output "Also update the existing per-user Sunshine copy under $UserPrefix so future service installs retain the custom binary."
    return
}
function UpdateUserCopy {
    $userRoot = Join-Path $UserPrefix 'sunshine\Sunshine'
    if (-not (Test-Path -LiteralPath (Join-Path $userRoot 'sunshine.exe'))) { return }
    $userBackup = Join-Path $UserPrefix ('pcg-backups\' + (Get-Date -Format 'yyyyMMdd-HHmmss'))
    $changed = New-Object System.Collections.Generic.List[object]
    $userConf = Join-Path $UserPrefix 'config\sunshine.conf'
    New-Item -ItemType Directory -Force -Path $userBackup | Out-Null
    if (Test-Path -LiteralPath $userConf) { Copy-Item -LiteralPath $userConf -Destination (Join-Path $userBackup 'sunshine.conf') }
    try {
        foreach ($entry in $entries) {
            $destination = Join-Path $userRoot $entry.path
            $old = Join-Path $userBackup $entry.path
            $existed = Test-Path -LiteralPath $destination
            if ($existed) { New-Item -ItemType Directory -Force -Path (Split-Path -Parent $old) | Out-Null; Copy-Item -LiteralPath $destination -Destination $old }
            $changed.Add([pscustomobject]@{ path=$destination; backup=$old; existed=$existed })
            New-Item -ItemType Directory -Force -Path (Split-Path -Parent $destination) | Out-Null
            Copy-Item -LiteralPath (Join-Path $Package $entry.path) -Destination $destination -Force
        }
        if (Test-Path -LiteralPath $userConf) { [void](Set-SunshineOption $userConf 'controller' 'enabled'); [void](Set-SunshineOption $userConf 'pcg_router' 'enabled') }
        Write-Output "Per-user Sunshine copy updated; backup: $userBackup"
    } catch {
        foreach ($entry in $changed) {
            if ($entry.existed) { Copy-Item -LiteralPath $entry.backup -Destination $entry.path -Force }
            elseif (Test-Path -LiteralPath $entry.path) { Remove-Item -LiteralPath $entry.path -Force }
        }
        if (Test-Path -LiteralPath (Join-Path $userBackup 'sunshine.conf')) { Copy-Item -LiteralPath (Join-Path $userBackup 'sunshine.conf') -Destination $userConf -Force }
        throw
    }
}
$principal = New-Object Security.Principal.WindowsPrincipal([Security.Principal.WindowsIdentity]::GetCurrent())
if (-not $principal.IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)) {
    if ($Elevated) { throw 'Administrator elevation was not granted.' }
    $launchRoot = Join-Path $UserPrefix 'deployments'
    New-Item -ItemType Directory -Force -Path $launchRoot | Out-Null
    if (-not $ResultFile) { $ResultFile = Join-Path $launchRoot ('sunshine-' + (Get-Date -Format 'yyyyMMdd-HHmmssfff') + '.json') }
    $bootstrap = Join-Path $launchRoot ('elevated-install-' + (Get-Date -Format 'yyyyMMdd-HHmmssfff') + '.ps1')
    Copy-Item -LiteralPath (Join-Path $PSScriptRoot 'elevated-install.ps1') -Destination $bootstrap
    $arguments = @('-NoProfile','-ExecutionPolicy','Bypass','-File',('"'+$bootstrap+'"'),'-Installer',('"'+$PSCommandPath+'"'),'-Package',('"'+$Package+'"'),'-ServiceRoot',('"'+$ServiceRoot+'"'),'-ResultFile',('"'+$ResultFile+'"'))
    $nativePowerShell = Join-Path $env:WINDIR 'System32\WindowsPowerShell\v1.0\powershell.exe'
    Write-Output "Windows administrator prompt; deployment result: $ResultFile"
    $process = Start-Process -FilePath $nativePowerShell -Verb RunAs -WindowStyle Hidden -PassThru -Wait -ArgumentList $arguments
    if (Test-Path -LiteralPath $ResultFile) { Get-Content -LiteralPath $ResultFile }
    if ($null -ne $process.ExitCode -and $process.ExitCode -ne 0) { throw "Sunshine update failed (exit $($process.ExitCode)). See $ResultFile" }
    if (-not (Test-Path -LiteralPath $ResultFile) -or -not (Get-Content -LiteralPath $ResultFile -Raw | ConvertFrom-Json).success) { throw "Sunshine update did not report success. See $ResultFile" }
    UpdateUserCopy
    return
}
function PairingSnapshot {
    $conf = Get-Content -LiteralPath (Join-Path $config 'sunshine.conf')
    $snapshot = @{}
    foreach ($name in 'file_state','credentials_file','cert','pkey') {
        $line = @($conf | Where-Object { $_ -match ('^\s*' + $name + '\s*=') }) | Select-Object -Last 1
        if (-not $line) { throw "Existing configuration must specify $name explicitly to preserve it." }
        $path = ($line -split '=',2)[1].Trim()
        if (-not [IO.Path]::IsPathRooted($path)) { $path = Join-Path $target $path }
        $snapshot[$name] = (Get-FileHash -LiteralPath $path -Algorithm SHA256).Hash
    }
    return $snapshot
}
function AssertPairing([hashtable]$Before) {
    $after = PairingSnapshot
    foreach ($name in $Before.Keys) { if ($after[$name] -ne $Before[$name]) { throw "Pairing material changed unexpectedly: $name" } }
}
function StartAndCheck {
    Start-Service SunshineService
    (Get-Service SunshineService).WaitForStatus('Running',[TimeSpan]::FromSeconds(15))
    $lines = Get-Content -LiteralPath (Join-Path $config 'sunshine.conf')
    $line = @($lines | Where-Object { $_ -match '^\s*bind_address\s*=' }) | Select-Object -Last 1
    if (-not $line) { throw 'Cannot verify router advertisement without bind_address.' }
    $address = ($line -split '=',2)[1].Trim()
    $portLine = @($lines | Where-Object { $_ -match '^\s*port\s*=' }) | Select-Object -Last 1
    $port = if ($portLine) { [int](($portLine -split '=',2)[1].Trim()) } else { 47989 }
    $deadline = (Get-Date).AddSeconds(30)
    do {
        try {
            $response = Invoke-WebRequest -UseBasicParsing -Uri "http://${address}:${port}/serverinfo" -TimeoutSec 2
            $content = if ($response.Content -is [byte[]]) { [Text.Encoding]::UTF8.GetString($response.Content) } else { [string]$response.Content }
            if ($content -match '<pcg_router>1</pcg_router>') { return }
        } catch { }
        Start-Sleep -Milliseconds 250
    } while ((Get-Date) -lt $deadline)
    throw 'Updated Sunshine did not advertise its controller router.'
}
$backup = Join-Path $ServiceRoot ('pcg-backups\' + (Get-Date -Format 'yyyyMMdd-HHmmss'))
$result = [ordered]@{ success = $false; backup = $backup; commit = $manifest.source.commit; pairing_preserved = $false; error = ''; rolled_back = $false }
$copied = New-Object System.Collections.Generic.List[object]
$wasRunning = (Get-Service SunshineService).Status -eq 'Running'
try {
    New-Item -ItemType Directory -Path $backup | Out-Null
    $acl = New-Object Security.AccessControl.DirectorySecurity
    $acl.SetAccessRuleProtection($true,$false)
    foreach ($sid in 'S-1-5-18','S-1-5-32-544') {
        $identity = New-Object Security.Principal.SecurityIdentifier($sid)
        $rule = New-Object Security.AccessControl.FileSystemAccessRule($identity,'FullControl','ContainerInherit,ObjectInherit','None','Allow')
        $acl.AddAccessRule($rule)
    }
    Set-Acl -LiteralPath $backup -AclObject $acl
    Stop-Service SunshineService -Force
    (Get-Service SunshineService).WaitForStatus('Stopped',[TimeSpan]::FromSeconds(15))
    $pairing = PairingSnapshot
    & robocopy.exe $config (Join-Path $backup 'config') /E /COPYALL /R:1 /W:1 /NFL /NDL /NJH /NJS /NP | Out-Null
    if ($LASTEXITCODE -ge 8) { throw 'Cannot back up the existing Sunshine configuration.' }
    foreach ($entry in $entries) {
        $destination = Join-Path $target $entry.path
        $old = Join-Path (Join-Path $backup 'files') $entry.path
        $existed = Test-Path -LiteralPath $destination
        if ($existed) { New-Item -ItemType Directory -Force -Path (Split-Path -Parent $old) | Out-Null; Copy-Item -LiteralPath $destination -Destination $old }
        $copied.Add([pscustomobject]@{ path=$destination; backup=$old; existed=$existed })
        New-Item -ItemType Directory -Force -Path (Split-Path -Parent $destination) | Out-Null
        Copy-Item -LiteralPath (Join-Path $Package $entry.path) -Destination $destination -Force
        if ((Get-FileHash -LiteralPath $destination -Algorithm SHA256).Hash -ne $entry.sha256) { throw "Installed file failed integrity check: $($entry.path)" }
    }
    [void](Set-SunshineOption (Join-Path $config 'sunshine.conf') 'controller' 'enabled')
    [void](Set-SunshineOption (Join-Path $config 'sunshine.conf') 'pcg_router' 'enabled')
    AssertPairing $pairing
    StartAndCheck
    AssertPairing $pairing
    try {
        $filters = Get-NetFirewallApplicationFilter -Program (Join-Path $target 'sunshine.exe') -PolicyStore ActiveStore
        $rules = @($filters | Get-NetFirewallRule | Where-Object { $_.Enabled -eq 'True' -and $_.Direction -eq 'Inbound' })
        $result['firewall'] = @($rules | ForEach-Object {
            $interfaces = $_ | Get-NetFirewallInterfaceFilter
            [ordered]@{ name=$_.DisplayName; action=$_.Action.ToString(); profile=$_.Profile.ToString(); interfaces=$interfaces.InterfaceAlias }
        })
    } catch { $result['firewall_check_error'] = $_.Exception.Message }
    $result.success = $true; $result.pairing_preserved = $true
} catch {
    $result.error = $_.Exception.Message
    try {
        Stop-Service SunshineService -Force -ErrorAction SilentlyContinue
        foreach ($entry in $copied) {
            if ($entry.existed) { Copy-Item -LiteralPath $entry.backup -Destination $entry.path -Force }
            elseif (Test-Path -LiteralPath $entry.path) { Remove-Item -LiteralPath $entry.path -Force }
        }
        if (Test-Path -LiteralPath (Join-Path $backup 'config')) {
            & robocopy.exe (Join-Path $backup 'config') $config /E /COPYALL /R:1 /W:1 /NFL /NDL /NJH /NJS /NP | Out-Null
            if ($LASTEXITCODE -ge 8) { throw 'Configuration rollback failed.' }
        }
        if ($wasRunning) { Start-Service SunshineService }
        $result.rolled_back = $true
    } catch { $result.error += '; rollback: ' + $_.Exception.Message }
} finally {
    if ($ResultFile) { $result | ConvertTo-Json | Set-Content -LiteralPath $ResultFile -Encoding UTF8 }
}
$result | ConvertTo-Json
if (-not $result.success) { exit 1 }
if (-not $Elevated) { UpdateUserCopy }
