# SPDX-License-Identifier: GPL-3.0-only
# Folder holding the Sunshine copy that SunshineService runs. The registered service is
# the source of truth, so an update or removal follows an earlier installation wherever it
# is; without a service it is the 64-bit Program Files. Call only from a 64-bit process:
# a 32-bit one resolves Program Files to "Program Files (x86)".
function Get-StreamServiceRoot {
    $service = Get-CimInstance Win32_Service -Filter "Name='SunshineService'" -ErrorAction SilentlyContinue
    if (-not $service -or -not $service.PathName) { return Join-Path ([Environment]::GetFolderPath('ProgramFiles')) 'ParsecStream' }
    # PathName is "<root>\Sunshine\tools\sunshinesvc.exe", as install-service.bat registers it.
    $root = Split-Path -Parent (Split-Path -Parent (Split-Path -Parent $service.PathName.Trim().Trim('"')))
    if ((Split-Path -Leaf $root) -ne 'ParsecStream') {
        throw "SunshineService belongs to another Sunshine installation ($($service.PathName)). Remove that service first; this target mirrors files into its own folder only."
    }
    return $root
}

# SPDX-License-Identifier: GPL-3.0-only
# Sets one `name = value` line in a sunshine.conf, keeping every other line and comment.
# Returns $true when the file changed, so the caller can report it.
function Set-SunshineOption([string]$ConfPath,[string]$Name,[string]$Value) {
    $lines = @(Get-Content -LiteralPath $ConfPath)
    $pattern = '^\s*' + [regex]::Escape($Name) + '\s*='
    $wanted = "$Name = $Value"
    $found = $false; $changed = $false
    for ($i = 0; $i -lt $lines.Count; $i++) {
        if ($lines[$i] -match $pattern) {
            $found = $true
            if ($lines[$i].Trim() -ne $wanted) { $lines[$i] = $wanted; $changed = $true }
        }
    }
    if (-not $found) { $lines += $wanted; $changed = $true }
    if ($changed) { [IO.File]::WriteAllLines($ConfPath,[string[]]$lines,(New-Object Text.UTF8Encoding($false))) }
    return $changed
}

