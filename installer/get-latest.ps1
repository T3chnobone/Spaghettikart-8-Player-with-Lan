# Downloads the newest SpaghettiKart LAN8 build from GitHub and installs it
# into -InstallDir. Run by the setup (and by "Check for updates").
#
# The build lives on the repo's `latest-build` branch as
# SpaghettiKart-LAN8-Windows.zip plus version.txt.
#
# Exit codes: 0 ok, 2 download failed, 3 bad zip, 4 game is running, 5 copy failed.

param(
    [Parameter(Mandatory = $true)][string]$InstallDir,
    [string]$Repo = "T3chnobone/Spaghettikart-8-Player-with-Lan",
    [string]$Branch = "latest-build",
    [string]$WorkDir = $env:TEMP
)

$ErrorActionPreference = "Stop"
$ProgressPreference = "SilentlyContinue"   # Invoke-WebRequest is very slow with the progress bar
[Net.ServicePointManager]::SecurityProtocol = [Net.SecurityProtocolType]::Tls12

$base = "https://raw.githubusercontent.com/$Repo/$Branch"
$work = Join-Path $WorkDir ("sk-lan8-" + [guid]::NewGuid().ToString("N"))
New-Item -ItemType Directory -Force -Path $work | Out-Null

function Done($code, $msg) {
    if ($msg) { Write-Output $msg }
    if ($code -ne 0 -and $msg) {
        # The setup shows this in its error box.
        try { Set-Content -LiteralPath (Join-Path $WorkDir "sk-lan8-error.txt") -Value $msg -Encoding ASCII } catch { }
    }
    Remove-Item -Recurse -Force -ErrorAction SilentlyContinue $work
    exit $code
}

# --- the game must not be running (its files would be locked) ---
$exe = Join-Path $InstallDir "Spaghettify.exe"
$running = Get-Process -Name "Spaghettify" -ErrorAction SilentlyContinue |
    Where-Object { $_.Path -and ($_.Path -ieq $exe) }
if ($running) { Done 4 "The game is running. Close SpaghettiKart and try again." }

# --- download (3 tries each on raw.githubusercontent.com and github.com) ---
$mirrors = @($base, "https://github.com/$Repo/raw/$Branch")
function Get-File([string]$name, [string]$outFile) {
    $last = $null
    foreach ($m in $mirrors) {
        for ($try = 1; $try -le 3; $try++) {
            try {
                if ($outFile) {
                    Invoke-WebRequest -UseBasicParsing -TimeoutSec 300 -Uri "$m/$name" -OutFile $outFile
                    if ((Get-Item -LiteralPath $outFile).Length -gt 0) { return $true }
                    throw "empty file"
                } else {
                    return (Invoke-WebRequest -UseBasicParsing -TimeoutSec 60 -Uri "$m/$name").Content
                }
            } catch {
                $last = $_.Exception.Message
                Write-Host "  try $try from $m failed: $last"
                Start-Sleep -Seconds (2 * $try)
            }
        }
    }
    throw $last
}

$version = "unknown"
try {
    $v = Get-File "version.txt" $null
    if ($v -is [byte[]]) { $v = [Text.Encoding]::ASCII.GetString($v) }
    $version = ([string]$v).Trim()
} catch { }
Write-Output "Newest build: $version"

$zip = Join-Path $work "game.zip"
try {
    Write-Output "Downloading $base/SpaghettiKart-LAN8-Windows.zip ..."
    Get-File "SpaghettiKart-LAN8-Windows.zip" $zip | Out-Null
} catch {
    Done 2 ("Download failed: " + $_.Exception.Message)
}

# --- unpack and find the folder that holds Spaghettify.exe ---
$unz = Join-Path $work "unz"
try {
    Expand-Archive -LiteralPath $zip -DestinationPath $unz -Force
} catch {
    Done 3 ("The download isn't a valid zip: " + $_.Exception.Message)
}
$found = Get-ChildItem -LiteralPath $unz -Recurse -Filter "Spaghettify.exe" | Select-Object -First 1
if (-not $found) { Done 3 "The download has no Spaghettify.exe in it." }
$src = $found.DirectoryName

# --- copy into the install folder ---
# The game itself (exe, DLLs, spaghetti.o2r, yamls, docs) is always updated.
# The player's assets and mods are only copied when they aren't there yet, so
# an update never replaces them:
#   - spaghettify.cfg.json (settings)
#   - anything in mods\ and textures\ (HD packs, replaced menu pictures)
#   - meta\mods.toml
#   - any .o2r / .otr other than spaghetti.o2r (e.g. mk64.o2r, texture packs)
# Never shipped, never touched: mk64.o2r, leaderboards.json, logs\, saves.
function Test-KeepIfPresent([string]$rel) {
    $r = $rel.Replace('/', '\').ToLowerInvariant()
    if ($r -eq "spaghettify.cfg.json") { return $true }
    if ($r -eq "meta\mods.toml") { return $true }
    if ($r.StartsWith("mods\") -or $r.StartsWith("textures\")) { return $true }
    if (($r.EndsWith(".o2r") -or $r.EndsWith(".otr")) -and ($r -ne "spaghetti.o2r")) { return $true }
    return $false
}

New-Item -ItemType Directory -Force -Path $InstallDir | Out-Null
$manifest = New-Object System.Collections.Generic.List[string]
$kept = 0
try {
    Get-ChildItem -LiteralPath $src -Recurse -File | ForEach-Object {
        $rel = $_.FullName.Substring($src.Length).TrimStart('\', '/')
        $dst = Join-Path $InstallDir $rel
        $manifest.Add($rel)
        if ((Test-KeepIfPresent $rel) -and (Test-Path -LiteralPath $dst)) {
            $kept++
            return
        }
        $dir = Split-Path -Parent $dst
        if (-not (Test-Path -LiteralPath $dir)) { New-Item -ItemType Directory -Force -Path $dir | Out-Null }
        Copy-Item -LiteralPath $_.FullName -Destination $dst -Force
    }
} catch {
    Done 5 ("Copying the game files failed: " + $_.Exception.Message)
}

# What the uninstaller removes, and which build is installed.
$manifest | Set-Content -LiteralPath (Join-Path $InstallDir "installed-files.txt") -Encoding ASCII
Set-Content -LiteralPath (Join-Path $InstallDir "version.txt") -Value $version -Encoding ASCII -NoNewline

Done 0 "Installed build $version ($($manifest.Count) files, kept $kept of your own assets/mods as they were)."
