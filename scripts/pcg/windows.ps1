# SPDX-License-Identifier: GPL-3.0-only
param(
    [Parameter(Mandatory=$true)]
    [ValidateSet('doctor','configure','build','test','package','release','install','install-plan')][string]$Action,
    [string]$BuildDirectory,
    [string]$MsysRoot = 'C:\msys64',
    [ValidateRange(1,64)][int]$Jobs = 4,
    [string]$Version = ((Get-Date -Format 'yyyy.Mdd') + '.1'),
    [string]$DependencyCache,
    [string]$Package,
    [string]$ServiceRoot,
    [string]$ResultFile,
    [string]$UserPrefix,
    [string]$TestFilter = 'Input*:PcgControllerFeedback.*:Config*:CryptoTest.*:ClientAuthorizationTest.*:PairingHttpHandlerTest.*:ControlPacketTests.*:StreamControlTests.*:ConfiguredGamepads/VirtualHidInputTest.*'
)
$ErrorActionPreference = 'Stop'
if ([Environment]::Is64BitOperatingSystem -and -not [Environment]::Is64BitProcess) {
    $native = Join-Path $env:WINDIR 'Sysnative\WindowsPowerShell\v1.0\powershell.exe'
    $arguments = @('-NoProfile','-ExecutionPolicy','Bypass','-File',$PSCommandPath)
    foreach ($parameter in $PSBoundParameters.GetEnumerator()) {
        $arguments += ('-' + $parameter.Key)
        $arguments += [string]$parameter.Value
    }
    $previousModules = $env:PSModulePath
    $env:PSModulePath = (Join-Path $env:WINDIR 'System32\WindowsPowerShell\v1.0\Modules') + ';' + $previousModules
    try { & $native @arguments; $nativeExit = $LASTEXITCODE }
    finally { $env:PSModulePath = $previousModules }
    exit $nativeExit
}
if ($env:OS -ne 'Windows_NT' -or -not [Environment]::Is64BitProcess) { throw 'Use 64-bit Windows PowerShell for the PCG service workflow.' }
$source = Split-Path -Parent (Split-Path -Parent $PSScriptRoot)
if (-not $BuildDirectory) { $BuildDirectory = Join-Path $source 'cmake-build-pcg' }
$BuildDirectory = [IO.Path]::GetFullPath($BuildDirectory)
if ((Split-Path -Leaf $BuildDirectory) -notlike 'cmake-build-*') { throw 'Build directory names must start with cmake-build-.' }
$latestPackage = Join-Path $BuildDirectory 'pcg-package-path.txt'
function BashQuote([string]$Value) { return "'" + $Value.Replace("'",("'" + [char]92 + "''")) + "'" }
function InvokeMsys([string]$Command) {
    $shell = Join-Path $MsysRoot 'msys2_shell.cmd'
    if (-not (Test-Path -LiteralPath $shell)) { throw "MSYS2 is missing: $shell. See docs/pcg-build.md." }
    $node = Split-Path -Parent (Get-Command node.exe -ErrorAction Stop).Source
    if ($node -notmatch '^[A-Za-z]:\\') { throw 'Node must be available from a local Windows drive.' }
    $nodePath = '/' + $node.Substring(0,1).ToLowerInvariant() + $node.Substring(2).Replace('\','/')
    $script = 'export PATH=' + (BashQuote $nodePath) + ':$PATH; cd ' + (BashQuote $source.Replace('\','/')) + ' && ' + $Command
    & $shell -defterm -here -no-start -ucrt64 -c $script
    if ($LASTEXITCODE -ne 0) { throw "MSYS2 $Action failed (exit $LASTEXITCODE)." }
}
function Configure {
    if ($Version -notmatch '^\d{4}\.\d{3,4}\.\d{1,6}$') { throw 'Version must use year.monthday.build notation, for example 2026.1212.1.' }
    if (-not (Test-Path -LiteralPath (Join-Path $source 'third-party\lizardbyte-common\CMakeLists.txt'))) { throw 'Initialize submodules: git submodule update --init --recursive' }
    $commit = (& git -c "safe.directory=$($source.Replace('\','/'))" -C $source rev-parse --short=8 HEAD).Trim()
    if ($LASTEXITCODE -ne 0) { throw 'Cannot identify Sunshine source revision.' }
    $branch = (& git -c "safe.directory=$($source.Replace('\','/'))" -C $source branch --show-current).Trim()
    if ($LASTEXITCODE -ne 0) { throw 'Cannot identify Sunshine branch.' }
    if (-not $DependencyCache) {
        $cache = Join-Path $BuildDirectory 'CMakeCache.txt'
        $line = if (Test-Path -LiteralPath $cache) { Get-Content -LiteralPath $cache | Where-Object { $_ -match '^CPM_SOURCE_CACHE:[^=]+=' } | Select-Object -First 1 }
        $DependencyCache = if ($line) { ($line -split '=',2)[1] } else { Join-Path $env:LOCALAPPDATA 'PrivateCloudGamingBuild\cpm' }
    }
    $environment = 'export BRANCH=' + (BashQuote $branch) + ' BUILD_VERSION=' + (BashQuote $Version) + ' COMMIT=' + (BashQuote $commit) + ' CLONE_URL=https://github.com/OhNoItIsYouAgain/Sunshine; '
    $environment += 'export GIT_CONFIG_COUNT=1 GIT_CONFIG_KEY_0=safe.directory GIT_CONFIG_VALUE_0=' + (BashQuote $source.Replace('\','/')) + '; '
    $arguments = '-S . -B ' + (BashQuote $BuildDirectory.Replace('\','/')) + ' -G Ninja -DCMAKE_BUILD_TYPE=Release -DBUILD_DOCS=OFF -DBUILD_TESTS=ON -DSUNSHINE_ENABLE_TRAY=OFF -DSUNSHINE_PUBLISHER_NAME=OhNoItIsYouAgain -DSUNSHINE_PUBLISHER_ISSUE_URL=https://github.com/OhNoItIsYouAgain/Sunshine/issues -DSUNSHINE_ASSETS_DIR=assets -DCPM_SOURCE_CACHE=' + (BashQuote ([IO.Path]::GetFullPath($DependencyCache).Replace('\','/')))
    InvokeMsys ($environment + 'cmake ' + $arguments)
}
function Build {
    InvokeMsys ('cmake --build ' + (BashQuote $BuildDirectory.Replace('\','/')) + ' --target sunshine web-ui --parallel ' + $Jobs)
}
function Test {
    InvokeMsys ('cmake --build ' + (BashQuote $BuildDirectory.Replace('\','/')) + ' --target test_sunshine --parallel ' + $Jobs + ' && cd ' + (BashQuote $BuildDirectory.Replace('\','/')) + ' && ./tests/test_sunshine.exe ' + (BashQuote ('--gtest_filter=' + $TestFilter)))
}
function PackageBuild {
    $destination = if ($Package) { [IO.Path]::GetFullPath($Package) } else { Join-Path $BuildDirectory ('pcg-packages\' + (Get-Date -Format 'yyyyMMdd-HHmmssfff')) }
    & (Join-Path $PSScriptRoot 'package-windows.ps1') -SunshineSource $source -BuildDirectory $BuildDirectory -Destination $destination -MsysRoot $MsysRoot
    [IO.File]::WriteAllText($latestPackage,$destination,(New-Object Text.UTF8Encoding($false)))
    Write-Output "Latest package pointer: $latestPackage"
}
switch ($Action) {
    'doctor' {
        foreach ($name in 'msys2_shell.cmd','ucrt64\bin\cmake.exe','ucrt64\bin\ninja.exe','ucrt64\bin\g++.exe') {
            if (-not (Test-Path -LiteralPath (Join-Path $MsysRoot $name))) { throw "Missing prerequisite: $name. See docs/pcg-build.md." }
        }
        Get-Command git.exe,node.exe -ErrorAction Stop | Select-Object Name,Source
        InvokeMsys 'cmake --version && c++ --version && node --version'
    }
    'configure' { Configure }
    'build' { Build }
    'test' { Test }
    'package' { PackageBuild }
    'release' { Configure; Build; Test; PackageBuild }
    { $_ -in 'install','install-plan' } {
        if (-not $Package) {
            if (-not (Test-Path -LiteralPath $latestPackage)) { throw 'Run make package first, or specify PACKAGE=path.' }
            $Package = [IO.File]::ReadAllText($latestPackage).Trim()
        }
        $parameters = @{ Package=$Package; Plan=($Action -eq 'install-plan') }
        if ($ServiceRoot) { $parameters.ServiceRoot=$ServiceRoot }
        if ($ResultFile) { $parameters.ResultFile=$ResultFile }
        if ($UserPrefix) { $parameters.UserPrefix=$UserPrefix }
        & (Join-Path $PSScriptRoot 'install-windows.ps1') @parameters
    }
}
