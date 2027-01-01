# Downloads one GhostlyDark MK64 Reloaded texture pack (SpaghettiKart .o2r)
# into <InstallDir>\mods, unless a pack of that kind is already there.
# Run by the setup. Exit codes: 0 ok or already there, 2 download failed.

param(
    [Parameter(Mandatory = $true)][string]$InstallDir,
    [Parameter(Mandatory = $true)][string]$Url,
    [Parameter(Mandatory = $true)][string]$Kind   # "hd" or "4k"
)

$ErrorActionPreference = "Stop"
$ProgressPreference = "SilentlyContinue"
[Net.ServicePointManager]::SecurityProtocol = [Net.SecurityProtocolType]::Tls12

$mods = Join-Path $InstallDir "mods"
New-Item -ItemType Directory -Force -Path $mods | Out-Null

# Same rule as the game: "sk-lite" is LITE, "sk-4k" / "...reloaded...4k..." is 4K, other
# "sk-hd" / "...reloaded..." files are HD.
function Get-Kind([string]$name) {
    $n = $name.ToLowerInvariant()
    $reloaded = $n.Contains("reloaded")
    if ($n.Contains("sk-lite") -or ($reloaded -and $n.Contains("lite"))) { return "lite" }
    if ($n.Contains("sk-4k") -or ($reloaded -and $n.Contains("4k"))) { return "4k" }
    if ($n.Contains("sk-hd") -or $reloaded) { return "hd" }
    return ""
}
$have = Get-ChildItem -LiteralPath $mods -File -ErrorAction SilentlyContinue |
    Where-Object { (Get-Kind $_.Name) -eq $Kind } | Select-Object -First 1
if ($have) { Write-Output "Already installed: mods\$($have.Name)"; exit 0 }

$name = [IO.Path]::GetFileName(([Uri]$Url).AbsolutePath)
$dst = Join-Path $mods $name
$tmp = "$dst.part"
Write-Output "Downloading $Url (this is large and can take a while) ..."
try {
    $wc = New-Object System.Net.WebClient
    $wc.DownloadFile($Url, $tmp)
    Move-Item -LiteralPath $tmp -Destination $dst -Force
} catch {
    Remove-Item -LiteralPath $tmp -Force -ErrorAction SilentlyContinue
    Write-Output ("Download failed: " + $_.Exception.Message)
    exit 2
}
Write-Output "Installed mods\$name"
exit 0
