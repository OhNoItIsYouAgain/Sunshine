# SPDX-License-Identifier: GPL-3.0-only
param(
    [string]$SunshineSource = (Split-Path -Parent (Split-Path -Parent $PSScriptRoot)),
    [string]$MsysRoot = 'C:\msys64',
    [string]$BuildDirectory,
    [string]$Destination
)
$ErrorActionPreference = 'Stop'
if (-not $BuildDirectory) { $BuildDirectory = Join-Path $SunshineSource 'cmake-build-pcg' }
if (-not $Destination) { $Destination = Join-Path $BuildDirectory ('pcg-packages\' + (Get-Date -Format 'yyyyMMdd-HHmmssfff')) }
$Destination = [IO.Path]::GetFullPath($Destination)
if (Test-Path -LiteralPath $Destination) { throw 'Use a new package directory to avoid mixing builds.' }
foreach ($required in 'sunshine.exe','assets\web\index.html') {
    if (-not (Test-Path -LiteralPath (Join-Path $BuildDirectory $required))) { throw "Build Sunshine and web-ui first: missing $required" }
}
$commit = (& git -c "safe.directory=$($SunshineSource.Replace('\','/'))" -C $SunshineSource rev-parse HEAD).Trim()
if ($LASTEXITCODE -ne 0) { throw 'Cannot identify Sunshine source revision' }
$dirty = @(& git -c "safe.directory=$($SunshineSource.Replace('\','/'))" -C $SunshineSource status --porcelain).Count -gt 0
New-Item -ItemType Directory -Path $Destination | Out-Null
Copy-Item -LiteralPath (Join-Path $BuildDirectory 'sunshine.exe') -Destination $Destination
Copy-Item -LiteralPath (Join-Path $MsysRoot 'ucrt64\bin\zlib1.dll') -Destination $Destination
Copy-Item -LiteralPath (Join-Path $BuildDirectory 'assets') -Destination $Destination -Recurse
# The runtime needs Windows shaders as well as common images and the built UI.
foreach ($assets in @((Join-Path $SunshineSource 'src_assets\common\assets'),(Join-Path $SunshineSource 'src_assets\windows\assets'))) {
    foreach ($item in Get-ChildItem -LiteralPath $assets) {
        if ($item.Name -ne 'web') { Copy-Item -LiteralPath $item.FullName -Destination (Join-Path $Destination 'assets') -Recurse -Force }
    }
}
$metadata = [ordered]@{
    source = 'https://github.com/OhNoItIsYouAgain/Sunshine'
    commit = $commit
    dirty = $dirty
    controller_router = $true
    created_utc = [DateTime]::UtcNow.ToString('o')
}
$metadata | ConvertTo-Json | Set-Content -LiteralPath (Join-Path $Destination 'PCG-build.json') -Encoding UTF8
$files = @(Get-ChildItem -LiteralPath $Destination -File -Recurse | ForEach-Object {
    [ordered]@{ path = $_.FullName.Substring($Destination.Length + 1).Replace('\','/'); sha256 = (Get-FileHash -LiteralPath $_.FullName -Algorithm SHA256).Hash }
})
[ordered]@{ schema = 1; source = $metadata; files = $files } | ConvertTo-Json -Depth 6 | Set-Content -LiteralPath (Join-Path $Destination 'pcg-manifest.json') -Encoding UTF8
Write-Output "Verified package candidate: $Destination ($($files.Count) files, source $commit, dirty=$dirty)"
