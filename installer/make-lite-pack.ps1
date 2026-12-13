# Makes the LITE texture pack: a copy of GhostlyDark's MK64 Reloaded HD pack
# (mods\...-sk-hd.o2r) with every picture shrunk to half its width and height
# (2x the N64 textures instead of 4x, a quarter of the memory). Written to
# mods\...-sk-lite.o2r, picked in Options > VIDEO SETTINGS > GRAPHICS: LITE.
# Run by the setup, or by hand:
#   powershell -ExecutionPolicy Bypass -File make-lite-pack.ps1 -InstallDir "<game folder>"
# Exit codes: 0 made or already there, 3 no HD pack to make it from, 4 failed.

param(
    [Parameter(Mandatory = $true)][string]$InstallDir
)

$ErrorActionPreference = "Stop"
Add-Type -AssemblyName System.IO.Compression
Add-Type -AssemblyName System.IO.Compression.FileSystem
Add-Type -AssemblyName System.Drawing

$mods = Join-Path $InstallDir "mods"
function Get-Name([string]$n) { return $n.ToLowerInvariant() }
$files = Get-ChildItem -LiteralPath $mods -File -Filter *.o2r -ErrorAction SilentlyContinue
$lite = $files | Where-Object { (Get-Name $_.Name).Contains("sk-lite") } | Select-Object -First 1
if ($lite) { Write-Output "Already there: mods\$($lite.Name)"; exit 0 }
$hd = $files | Where-Object { (Get-Name $_.Name).Contains("sk-hd") } | Select-Object -First 1
if (-not $hd) { Write-Output "No HD pack (mods\*-sk-hd.o2r) to make LITE from."; exit 3 }

$dstName = $hd.Name -replace "(?i)sk-hd", "sk-lite"
$dst = Join-Path $mods $dstName
$tmp = "$dst.part"
Write-Output "Making mods\$dstName from mods\$($hd.Name) (takes a few minutes) ..."

# Shrinks one PNG to half size. Clamped edges so borders don't go dark.
function Shrink-Png([byte[]]$bytes) {
    $in = New-Object System.IO.MemoryStream(, $bytes)
    $src = [System.Drawing.Image]::FromStream($in)
    try {
        $w = [Math]::Max(1, [int][Math]::Floor($src.Width / 2))
        $h = [Math]::Max(1, [int][Math]::Floor($src.Height / 2))
        if ($w -eq $src.Width -and $h -eq $src.Height) { return $bytes }
        $bmp = New-Object System.Drawing.Bitmap($w, $h, [System.Drawing.Imaging.PixelFormat]::Format32bppArgb)
        $g = [System.Drawing.Graphics]::FromImage($bmp)
        $attr = New-Object System.Drawing.Imaging.ImageAttributes
        try {
            $g.CompositingMode = [System.Drawing.Drawing2D.CompositingMode]::SourceCopy
            $g.CompositingQuality = [System.Drawing.Drawing2D.CompositingQuality]::HighQuality
            $g.InterpolationMode = [System.Drawing.Drawing2D.InterpolationMode]::HighQualityBicubic
            $g.PixelOffsetMode = [System.Drawing.Drawing2D.PixelOffsetMode]::HighQuality
            $g.SmoothingMode = [System.Drawing.Drawing2D.SmoothingMode]::HighQuality
            $attr.SetWrapMode([System.Drawing.Drawing2D.WrapMode]::TileFlipXY)
            $rect = New-Object System.Drawing.Rectangle(0, 0, $w, $h)
            $g.DrawImage($src, $rect, 0, 0, $src.Width, $src.Height, [System.Drawing.GraphicsUnit]::Pixel, $attr)
            $out = New-Object System.IO.MemoryStream
            $bmp.Save($out, [System.Drawing.Imaging.ImageFormat]::Png)
            return $out.ToArray()
        } finally { $attr.Dispose(); $g.Dispose(); $bmp.Dispose() }
    } finally { $src.Dispose(); $in.Dispose() }
}

$zin = $null; $zout = $null
try {
    Remove-Item -LiteralPath $tmp -Force -ErrorAction SilentlyContinue
    $zin = [System.IO.Compression.ZipFile]::OpenRead($hd.FullName)
    $zout = [System.IO.Compression.ZipFile]::Open($tmp, [System.IO.Compression.ZipArchiveMode]::Create)
    $total = $zin.Entries.Count; $done = 0; $shown = -1
    foreach ($e in $zin.Entries) {
        $done++
        $pct = [int](100 * $done / $total)
        if ($pct % 10 -eq 0 -and $pct -ne $shown) { Write-Output "  $pct%"; $shown = $pct }
        if ($e.FullName.EndsWith("/")) {
            [void]$zout.CreateEntry($e.FullName)
            continue
        }
        $s = $e.Open(); $ms = New-Object System.IO.MemoryStream
        $s.CopyTo($ms); $s.Dispose()
        $bytes = $ms.ToArray(); $ms.Dispose()
        $level = [System.IO.Compression.CompressionLevel]::NoCompression
        if ($e.FullName.ToLowerInvariant().EndsWith(".png")) {
            try { $bytes = Shrink-Png $bytes } catch { Write-Output "  kept as is: $($e.FullName)" }
        } elseif ($e.FullName -eq "mods.toml") {
            $text = [Text.Encoding]::UTF8.GetString($bytes) -replace 'name = "([^"]*)"', 'name = "$1-Lite"'
            $bytes = [Text.Encoding]::UTF8.GetBytes($text)
            $level = [System.IO.Compression.CompressionLevel]::Optimal
        }
        $o = $zout.CreateEntry($e.FullName, $level).Open()
        $o.Write($bytes, 0, $bytes.Length); $o.Dispose()
    }
    $zout.Dispose(); $zout = $null
    $zin.Dispose(); $zin = $null
    Move-Item -LiteralPath $tmp -Destination $dst -Force
} catch {
    if ($zout) { $zout.Dispose() }
    if ($zin) { $zin.Dispose() }
    Remove-Item -LiteralPath $tmp -Force -ErrorAction SilentlyContinue
    Write-Output ("Couldn't make the LITE pack: " + $_.Exception.Message)
    exit 4
}
Write-Output "Made mods\$dstName"
exit 0
