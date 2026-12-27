<#
.SYNOPSIS
    Generates Clean Minimal Glass native HUD .ntt textures from read-only C:\Nage9-TH\interface originals.
    NEVER modifies any file inside C:\Nage9-TH.
    Writes .ntt outputs to deliverables\...\patches\files\interface\... and preview PNGs to scratch.
#>
param(
    [string]$SourceRoot = 'C:\Nage9-TH\interface',
    [string]$PatchFilesRoot = 'C:\Users\admin\Documents\ChatGPT\N-age\deliverables\Nage9-VM-192.168.1.13\Web-Registration\patches\files',
    [string]$PreviewDir = 'C:\Users\admin\.gemini\antigravity\brain\44c55e5a-977a-411d-940d-2be6321c763d\scratch\ui_reskin_preview'
)

$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName System.Drawing

New-Item -ItemType Directory -Path $PreviewDir -Force | Out-Null

function Clamp-Byte([double]$v) {
    if ($v -lt 0) { return [byte]0 }
    if ($v -gt 255) { return [byte]255 }
    return [byte][Math]::Round($v)
}

function Lerp([double]$a, [double]$b, [double]$t) {
    if ($t -lt 0) { $t = 0 }
    if ($t -gt 1) { $t = 1 }
    return $a + ($b - $a) * $t
}

function Save-PreviewPng([byte[]]$abgr, [int]$w, [int]$h, [string]$outPath) {
    $n = $w * $h
    $bgra = New-Object byte[] ($n * 4)
    for ($i = 0; $i -lt $n; $i++) {
        $si = $i * 4
        $bgra[$si + 0] = $abgr[$si + 1] # B
        $bgra[$si + 1] = $abgr[$si + 2] # G
        $bgra[$si + 2] = $abgr[$si + 3] # R
        $bgra[$si + 3] = $abgr[$si + 0] # A
    }
    $bmp = New-Object System.Drawing.Bitmap($w, $h, [System.Drawing.Imaging.PixelFormat]::Format32bppArgb)
    $rect = New-Object System.Drawing.Rectangle(0, 0, $w, $h)
    $bd = $bmp.LockBits($rect, [System.Drawing.Imaging.ImageLockMode]::WriteOnly, [System.Drawing.Imaging.PixelFormat]::Format32bppArgb)
    [System.Runtime.InteropServices.Marshal]::Copy($bgra, 0, $bd.Scan0, $n * 4)
    $bmp.UnlockBits($bd)
    $bmp.Save($outPath, [System.Drawing.Imaging.ImageFormat]::Png)
    $bmp.Dispose()
}

function Load-Ntt([string]$path) {
    if (-not (Test-Path $path)) { throw "Missing source .ntt: $path" }
    $raw = [System.IO.File]::ReadAllBytes($path)
    if ($raw.Length -lt 6 -or $raw[0] -ne 1 -or $raw[5] -ne 32) {
        throw "Unsupported .ntt header in $path (ver=$($raw[0]) bpp=$($raw[5]))"
    }
    $w = [BitConverter]::ToUInt16($raw, 1)
    $h = [BitConverter]::ToUInt16($raw, 3)
    $expected = 6 + ($w * $h * 4)
    if ($raw.Length -ne $expected) {
        throw "Unexpected byte length in ${path}: got $($raw.Length), expected $expected"
    }
    $pix = New-Object byte[] ($w * $h * 4)
    [Array]::Copy($raw, 6, $pix, 0, $pix.Length)
    return @{ Width = $w; Height = $h; Header = $raw[0..5]; Pixels = $pix }
}

function Write-Ntt([string]$relPath, [byte[]]$header, [byte[]]$pix, [int]$w, [int]$h) {
    $outPath = Join-Path $PatchFilesRoot $relPath
    $parent = Split-Path -Parent $outPath
    New-Item -ItemType Directory -Path $parent -Force | Out-Null

    $buf = New-Object byte[] (6 + $pix.Length)
    [Array]::Copy($header, 0, $buf, 0, 6)
    [Array]::Copy($pix, 0, $buf, 6, $pix.Length)
    [System.IO.File]::WriteAllBytes($outPath, $buf)

    $prevName = $relPath.Replace('\', '_').Replace('/', '_') + '.png'
    Save-PreviewPng $pix $w $h (Join-Path $PreviewDir $prevName)
    $hash = (Get-FileHash -Path $outPath -Algorithm SHA256).Hash.ToLowerInvariant()
    Write-Output "BUILT $relPath (${w}x${h}@32, $($buf.Length) bytes, sha256=$($hash.Substring(0,12))...)"
}

function Map-GlassObsidian([double]$luma, [int]$origA, [double]$rimBoost = 1.0) {
    $t = [Math]::Min(1.0, [Math]::Max(0.0, $luma / 255.0))
    if ($t -gt 0.56) {
        # Crisp thin silver-cyan glass rim/highlight
        $k = ($t - 0.56) / 0.44
        $r = Lerp 64 (118 * $rimBoost) $k
        $g = Lerp 96 (158 * $rimBoost) $k
        $b = Lerp 130 (196 * $rimBoost) $k
        $a = [Math]::Min($origA, 224)
        return @((Clamp-Byte $a), (Clamp-Byte $b), (Clamp-Byte $g), (Clamp-Byte $r))
    } elseif ($t -gt 0.34) {
        # Subtle frosted slate mid-tone
        $k = ($t - 0.34) / 0.22
        $r = Lerp 22 46 $k
        $g = Lerp 30 62 $k
        $b = Lerp 44 84 $k
        $a = [Math]::Min($origA, 210)
        return @((Clamp-Byte $a), (Clamp-Byte $b), (Clamp-Byte $g), (Clamp-Byte $r))
    } else {
        # Deep frosted obsidian body
        $k = $t / 0.34
        $r = Lerp 10 22 $k
        $g = Lerp 14 30 $k
        $b = Lerp 22 44 $k
        $a = [Math]::Min($origA, 205)
        return @((Clamp-Byte $a), (Clamp-Byte $b), (Clamp-Byte $g), (Clamp-Byte $r))
    }
}

function Map-GlassButton([double]$luma, [int]$origA, [double]$tr, [double]$tg, [double]$tb) {
    $t = [Math]::Min(1.0, [Math]::Max(0.0, $luma / 255.0))
    if ($t -gt 0.68) {
        $k = ($t - 0.68) / 0.32
        $r = Lerp ($tr * 1.15) ($tr * 1.55 + 24) $k
        $g = Lerp ($tg * 1.15) ($tg * 1.55 + 26) $k
        $b = Lerp ($tb * 1.15) ($tb * 1.55 + 30) $k
        $a = [Math]::Min($origA, 222)
        return @((Clamp-Byte $a), (Clamp-Byte $b), (Clamp-Byte $g), (Clamp-Byte $r))
    } else {
        $k = $t / 0.68
        $r = Lerp ($tr * 0.45) ($tr * 1.10) $k
        $g = Lerp ($tg * 0.45) ($tg * 1.10) $k
        $b = Lerp ($tb * 0.45) ($tb * 1.10) $k
        $a = [Math]::Min($origA, 212)
        return @((Clamp-Byte $a), (Clamp-Byte $b), (Clamp-Byte $g), (Clamp-Byte $r))
    }
}

# 1. interface/UI/Main/ui_main_1.ntt (256x256)
$tex = Load-Ntt (Join-Path $SourceRoot 'UI\Main\ui_main_1.ntt')
$p = $tex.Pixels; $w = $tex.Width; $h = $tex.Height
for ($y = 0; $y -lt $h; $y++) {
    for ($x = 0; $x -lt $w; $x++) {
        $i = ($y * $w + $x) * 4
        $a = [int]$p[$i]; if ($a -eq 0) { continue }
        $b = [int]$p[$i+1]; $g = [int]$p[$i+2]; $r = [int]$p[$i+3]
        $minC = [Math]::Min($r, [Math]::Min($g, $b))
        $maxC = [Math]::Max($r, [Math]::Max($g, $b))
        $luma = 0.299 * $r + 0.587 * $g + 0.114 * $b
        # Preserve crisp white/light-gray text & icons
        if ($minC -gt 192 -and ($maxC - $minC) -lt 40) { continue }
        # Preserve red cancel button & magenta mission icon accents
        if ($r -gt ($g + 38) -and $r -gt ($b + 25)) { continue }
        if ($r -gt 140 -and $b -gt 140 -and $g -lt 110) { continue }
        # Convert warm olive/khaki/tan metallic frames and dark brown backgrounds
        if (($r -ge ($b + 5) -and $g -ge ($b + 3)) -or ($maxC - $minC -le 22 -and $luma -lt 135)) {
            $np = Map-GlassObsidian $luma $a 1.0
            $p[$i] = $np[0]; $p[$i+1] = $np[1]; $p[$i+2] = $np[2]; $p[$i+3] = $np[3]
        }
    }
}
Write-Ntt 'interface\UI\Main\ui_main_1.ntt' $tex.Header $p $w $h

# 2. interface/UI/Main/ui_main_2.ntt (256x256)
$tex = Load-Ntt (Join-Path $SourceRoot 'UI\Main\ui_main_2.ntt')
$p = $tex.Pixels; $w = $tex.Width; $h = $tex.Height
for ($y = 0; $y -lt $h; $y++) {
    for ($x = 0; $x -lt $w; $x++) {
        $i = ($y * $w + $x) * 4
        $a = [int]$p[$i]; if ($a -eq 0) { continue }
        $b = [int]$p[$i+1]; $g = [int]$p[$i+2]; $r = [int]$p[$i+3]
        $minC = [Math]::Min($r, [Math]::Min($g, $b))
        $maxC = [Math]::Max($r, [Math]::Max($g, $b))
        $luma = 0.299 * $r + 0.587 * $g + 0.114 * $b
        # Preserve crisp white numerals "1 2 3 4" and Thai text
        if ($minC -gt 196 -and ($maxC - $minC) -lt 36) { continue }
        # HP / SP small badge area (y=62..82, x=0..46)
        if ($y -ge 62 -and $y -le 82 -and $x -lt 46) {
            if ($x -lt 23 -and $r -gt $b + 40) {
                # Refined crimson HP badge
                $p[$i] = 235; $p[$i+1] = 72; $p[$i+2] = 34; $p[$i+3] = (Clamp-Byte ([Math]::Min(255, $r * 0.96)))
                continue
            }
            if ($x -ge 22 -and $b -gt $r + 40) {
                # Refined ice-blue SP badge
                $p[$i] = 235; $p[$i+1] = 236; $p[$i+2] = 160; $p[$i+3] = 22
                continue
            }
        }
        # Convert loud magenta/pink ▲ chevron buttons into sleek cyan glass chevrons
        if ($r -gt 135 -and $b -gt 115 -and ($r + $b) -gt ($g * 2.22)) {
            $k = [Math]::Min(1.0, $luma / 225.0)
            $p[$i] = [Math]::Min($a, 226)
            $p[$i+1] = Clamp-Byte (Lerp 120 250 $k)
            $p[$i+2] = Clamp-Byte (Lerp 96 205 $k)
            $p[$i+3] = Clamp-Byte (Lerp 30 105 $k)
            continue
        }
        # Convert bright yellow ▶ arrow icon into crisp silver-cyan glass arrow
        if ($y -ge 62 -and $y -le 112 -and $x -ge 195 -and $x -le 235 -and $r -gt 180 -and $g -gt 150 -and $b -lt 110) {
            $k = [Math]::Min(1.0, $luma / 235.0)
            $p[$i] = [Math]::Min($a, 232)
            $p[$i+1] = Clamp-Byte (Lerp 165 252 $k)
            $p[$i+2] = Clamp-Byte (Lerp 140 225 $k)
            $p[$i+3] = Clamp-Byte (Lerp 60 155 $k)
            continue
        }
        # Clean slate blue inside 1/2/3/4 slot wells (y=0..56, x=0..152)
        if ($y -le 56 -and $x -le 152 -and $b -ge $r + 8 -and $luma -lt 175) {
            $k = $luma / 175.0
            $p[$i] = [Math]::Min($a, 200)
            $p[$i+1] = Clamp-Byte (Lerp 28 66 $k)
            $p[$i+2] = Clamp-Byte (Lerp 20 48 $k)
            $p[$i+3] = Clamp-Byte (Lerp 14 34 $k)
            continue
        }
        # Everything olive/khaki/tan/dark neutral -> Clean Minimal Glass
        if (($r -ge ($b + 4) -and $g -ge ($b + 2)) -or ($maxC - $minC -le 24 -and $luma -lt 175)) {
            $np = Map-GlassObsidian $luma $a 1.0
            $p[$i] = $np[0]; $p[$i+1] = $np[1]; $p[$i+2] = $np[2]; $p[$i+3] = $np[3]
        }
    }
}
Write-Ntt 'interface\UI\Main\ui_main_2.ntt' $tex.Header $p $w $h

# 3. interface/UI/Main/ui_main_3.ntt (256x256)
$tex = Load-Ntt (Join-Path $SourceRoot 'UI\Main\ui_main_3.ntt')
$p = $tex.Pixels; $w = $tex.Width; $h = $tex.Height
for ($y = 0; $y -lt $h; $y++) {
    for ($x = 0; $x -lt $w; $x++) {
        $i = ($y * $w + $x) * 4
        $a = [int]$p[$i]; if ($a -eq 0) { continue }
        $b = [int]$p[$i+1]; $g = [int]$p[$i+2]; $r = [int]$p[$i+3]
        $minC = [Math]::Min($r, [Math]::Min($g, $b))
        $maxC = [Math]::Max($r, [Math]::Max($g, $b))
        $luma = 0.299 * $r + 0.587 * $g + 0.114 * $b
        # Preserve top row icons & white text labels
        if ($y -lt 48) { continue }
        # Top-right "เพื่อน" / "เมนู" pill templates (y=52..118)
        if ($y -ge 52 -and $y -le 118 -and $x -ge 150) {
            if ($y -le 88) {
                # Soft rose-slate glass pill (เมนู)
                $np = Map-GlassButton $luma $a 74 38 56
                $p[$i] = $np[0]; $p[$i+1] = $np[1]; $p[$i+2] = $np[2]; $p[$i+3] = $np[3]
                continue
            } else {
                # Keep small mail envelope icon crisp
                if ($b -gt $g + 25 -and $b -gt $r + 25) { continue }
                $np = Map-GlassButton $luma $a 28 66 72
                $p[$i] = $np[0]; $p[$i+1] = $np[1]; $p[$i+2] = $np[2]; $p[$i+3] = $np[3]
                continue
            }
        }
        # Lower dialog mustard buttons (y=170..202)
        if ($y -ge 170 -and $y -le 205 -and $r -gt $b + 28 -and $g -gt $b + 16) {
            $np = Map-GlassButton $luma $a 38 66 94
            $p[$i] = $np[0]; $p[$i+1] = $np[1]; $p[$i+2] = $np[2]; $p[$i+3] = $np[3]
            continue
        }
        # Rest of olive/khaki frame -> Clean Minimal Glass
        if ($y -ge 124 -and (($r -ge ($b + 4) -and $g -ge ($b + 2)) -or ($maxC - $minC -le 24 -and $luma -lt 185))) {
            $np = Map-GlassObsidian $luma $a 1.0
            $p[$i] = $np[0]; $p[$i+1] = $np[1]; $p[$i+2] = $np[2]; $p[$i+3] = $np[3]
        }
    }
}
Write-Ntt 'interface\UI\Main\ui_main_3.ntt' $tex.Header $p $w $h

# 4. interface/UI/Main/ui_main_4.ntt (256x256) - F1..F5 skill hotbar frame + 2x6 panel
$tex = Load-Ntt (Join-Path $SourceRoot 'UI\Main\ui_main_4.ntt')
$p = $tex.Pixels; $w = $tex.Width; $h = $tex.Height
for ($y = 0; $y -lt $h; $y++) {
    for ($x = 0; $x -lt $w; $x++) {
        $i = ($y * $w + $x) * 4
        $a = [int]$p[$i]; if ($a -eq 0) { continue }
        $b = [int]$p[$i+1]; $g = [int]$p[$i+2]; $r = [int]$p[$i+3]
        $minC = [Math]::Min($r, [Math]::Min($g, $b))
        $maxC = [Math]::Max($r, [Math]::Max($g, $b))
        $luma = 0.299 * $r + 0.587 * $g + 0.114 * $b
        # Lower 2x6 mustard buttons (y >= 115)
        if ($y -ge 115 -and $r -gt $b + 30 -and $g -gt $b + 18) {
            $np = Map-GlassButton $luma $a 34 54 78
            $p[$i] = $np[0]; $p[$i+1] = $np[1]; $p[$i+2] = $np[2]; $p[$i+3] = $np[3]
            continue
        }
        # Clean Minimal Glass for F1-F5 hotbar frame (y=0..76) and lower frame (y>=92)
        if (($r -ge ($b + 2) -and $g -ge ($b + 1)) -or ($maxC - $minC -le 26)) {
            $np = Map-GlassObsidian $luma $a 1.05
            $p[$i] = $np[0]; $p[$i+1] = $np[1]; $p[$i+2] = $np[2]; $p[$i+3] = $np[3]
        }
    }
}
Write-Ntt 'interface\UI\Main\ui_main_4.ntt' $tex.Header $p $w $h

# 5. hp_gauge.ntt (16x256) - Luminous crimson vertical glass gradient
$tex = Load-Ntt (Join-Path $SourceRoot 'UI\Main\hp_gauge.ntt')
$p = $tex.Pixels; $w = $tex.Width; $h = $tex.Height
for ($y = 0; $y -lt $h; $y++) {
    $ty = $y / [double]($h - 1)
    for ($x = 0; $x -lt $w; $x++) {
        $i = ($y * $w + $x) * 4
        $a = [int]$p[$i]; if ($a -eq 0) { continue }
        $sheen = if ($x -ge 2 -and $x -le 5) { 1.16 } elseif ($x -ge 12) { 0.80 } else { 1.0 }
        $r = (Lerp 251 159 $ty) * $sheen
        $g = (Lerp 113 18 $ty) * $sheen
        $b = (Lerp 133 57 $ty) * $sheen
        $p[$i] = [Math]::Min($a, 240)
        $p[$i+1] = Clamp-Byte $b; $p[$i+2] = Clamp-Byte $g; $p[$i+3] = Clamp-Byte $r
    }
}
Write-Ntt 'interface\UI\Main\hp_gauge.ntt' $tex.Header $p $w $h

# 6. sp_gauge.ntt (16x256) - Luminous sapphire/cyan vertical glass gradient
$tex = Load-Ntt (Join-Path $SourceRoot 'UI\Main\sp_gauge.ntt')
$p = $tex.Pixels; $w = $tex.Width; $h = $tex.Height
for ($y = 0; $y -lt $h; $y++) {
    $ty = $y / [double]($h - 1)
    for ($x = 0; $x -lt $w; $x++) {
        $i = ($y * $w + $x) * 4
        $a = [int]$p[$i]; if ($a -eq 0) { continue }
        $sheen = if ($x -ge 2 -and $x -le 5) { 1.15 } elseif ($x -ge 12) { 0.80 } else { 1.0 }
        $r = (Lerp 125 2 $ty) * $sheen
        $g = (Lerp 211 132 $ty) * $sheen
        $b = (Lerp 252 199 $ty) * $sheen
        $p[$i] = [Math]::Min($a, 240)
        $p[$i+1] = Clamp-Byte $b; $p[$i+2] = Clamp-Byte $g; $p[$i+3] = Clamp-Byte $r
    }
}
Write-Ntt 'interface\UI\Main\sp_gauge.ntt' $tex.Header $p $w $h

# 7. st_gauge.ntt (128x16) - Luminous emerald horizontal glass gradient
$tex = Load-Ntt (Join-Path $SourceRoot 'UI\Main\st_gauge.ntt')
$p = $tex.Pixels; $w = $tex.Width; $h = $tex.Height
for ($y = 0; $y -lt $h; $y++) {
    $sheen = if ($y -le 4) { 1.16 } elseif ($y -ge 12) { 0.80 } else { 1.0 }
    for ($x = 0; $x -lt $w; $x++) {
        $i = ($y * $w + $x) * 4
        $a = [int]$p[$i]; if ($a -eq 0) { continue }
        $tx = $x / [double]($w - 1)
        $r = (Lerp 16 110 $tx) * $sheen
        $g = (Lerp 185 231 $tx) * $sheen
        $b = (Lerp 129 183 $tx) * $sheen
        $p[$i] = [Math]::Min($a, 238)
        $p[$i+1] = Clamp-Byte $b; $p[$i+2] = Clamp-Byte $g; $p[$i+3] = Clamp-Byte $r
    }
}
Write-Ntt 'interface\UI\Main\st_gauge.ntt' $tex.Header $p $w $h

# 8. exp_gauge.ntt (64x8) - Cyan-indigo horizontal glass gradient
$tex = Load-Ntt (Join-Path $SourceRoot 'UI\Main\exp_gauge.ntt')
$p = $tex.Pixels; $w = $tex.Width; $h = $tex.Height
for ($y = 0; $y -lt $h; $y++) {
    $sheen = if ($y -le 2) { 1.14 } else { 0.92 }
    for ($x = 0; $x -lt $w; $x++) {
        $i = ($y * $w + $x) * 4
        $a = [int]$p[$i]; if ($a -eq 0) { continue }
        $tx = $x / [double]($w - 1)
        $r = (Lerp 56 99 $tx) * $sheen
        $g = (Lerp 189 102 $tx) * $sheen
        $b = (Lerp 248 241 $tx) * $sheen
        $p[$i] = [Math]::Min($a, 238)
        $p[$i+1] = Clamp-Byte $b; $p[$i+2] = Clamp-Byte $g; $p[$i+3] = Clamp-Byte $r
    }
}
Write-Ntt 'interface\UI\Main\exp_gauge.ntt' $tex.Header $p $w $h

# 9 & 10. interface/chat_main.ntt (256x128) & chat_sub.ntt (64x128)
foreach ($chatRel in @('chat_main.ntt', 'chat_sub.ntt')) {
    $tex = Load-Ntt (Join-Path $SourceRoot $chatRel)
    $p = $tex.Pixels; $w = $tex.Width; $h = $tex.Height
    for ($y = 0; $y -lt $h; $y++) {
        for ($x = 0; $x -lt $w; $x++) {
            $i = ($y * $w + $x) * 4
            $a = [int]$p[$i]; if ($a -eq 0) { continue }
            $b = [int]$p[$i+1]; $g = [int]$p[$i+2]; $r = [int]$p[$i+3]
            $luma = 0.299 * $r + 0.587 * $g + 0.114 * $b
            # Yellow header tab ("แชท") -> frosted cyan-slate glass with crisp off-white text
            if ($y -lt 18 -and $r -gt $b + 40 -and $g -gt $b + 30) {
                if ($luma -lt 105) {
                    # Dark Thai text inside yellow tab -> make bright crisp off-white!
                    $p[$i] = 240; $p[$i+1] = 248; $p[$i+2] = 244; $p[$i+3] = 238
                } else {
                    # Yellow tab fill -> dark obsidian-cyan glass
                    $topLine = ($y -le 4)
                    if ($topLine) {
                        $p[$i] = 215; $p[$i+1] = 242; $p[$i+2] = 186; $p[$i+3] = 56
                    } else {
                        $p[$i] = 198; $p[$i+1] = 48; $p[$i+2] = 32; $p[$i+3] = 20
                    }
                }
                continue
            }
            # Crisp dark text anywhere else in header tab -> bright off-white
            if ($y -lt 18 -and $x -lt 85 -and $luma -lt 70) {
                $p[$i] = 235; $p[$i+1] = 248; $p[$i+2] = 242; $p[$i+3] = 232
                continue
            }
            # Silver/gray chat frame -> frosted obsidian glass with hairline border
            $np = Map-GlassObsidian $luma ([Math]::Min($a, 195)) 0.92
            $p[$i] = $np[0]; $p[$i+1] = $np[1]; $p[$i+2] = $np[2]; $p[$i+3] = $np[3]
        }
    }
    Write-Ntt ("interface\$chatRel") $tex.Header $p $w $h
}

# 11. interface/UI/messagebox.ntt (256x256) - Reskin ONLY F1-F5 hotbar & right companion frame (x=0..218, y=64..120)!
# Top skill icons (y<64) and bottom Thai dialog buttons (y>120) stay 100% untouched.
$tex = Load-Ntt (Join-Path $SourceRoot 'UI\messagebox.ntt')
$p = $tex.Pixels; $w = $tex.Width; $h = $tex.Height
for ($y = 64; $y -le 120; $y++) {
    for ($x = 0; $x -le 218; $x++) {
        $i = ($y * $w + $x) * 4
        $a = [int]$p[$i]; if ($a -eq 0) { continue }
        $b = [int]$p[$i+1]; $g = [int]$p[$i+2]; $r = [int]$p[$i+3]
        $luma = 0.299 * $r + 0.587 * $g + 0.114 * $b
        # Detect F1..F5 warm gold/brown text glyph pixels inside the 5 key wells (x=8..146, y=79..100)
        $isGlyphZone = ($x -ge 8 -and $x -le 146 -and $y -ge 79 -and $y -le 100)
        if ($isGlyphZone -and $luma -ge 66 -and $r -ge ($b + 26) -and $g -ge ($b + 12)) {
            # Crisp pale silver-cyan F1..F5 lettering
            $k = [Math]::Min(1.0, ($luma - 66.0) / 110.0)
            $p[$i]   = [Math]::Min($a, 240)
            $p[$i+1] = Clamp-Byte (Lerp 185 250 $k)
            $p[$i+2] = Clamp-Byte (Lerp 168 228 $k)
            $p[$i+3] = Clamp-Byte (Lerp 130 205 $k)
            continue
        }
        # Clean Minimal Glass mapping for frame, bevels, and dark slot interiors
        $t = [Math]::Min(1.0, [Math]::Max(0.0, $luma / 255.0))
        if ($t -gt 0.58) {
            # Crisp thin sky-blue / silver glass highlight on bright bevel pixels
            $k = ($t - 0.58) / 0.42
            $nr = Lerp 52 108 $k
            $ng = Lerp 98 188 $k
            $nb = Lerp 142 238 $k
            $na = [Math]::Min($a, 228)
        } elseif ($t -gt 0.34) {
            # Slate-navy body (#0F172A .. #1E293B)
            $k = ($t - 0.34) / 0.24
            $nr = Lerp 16 32 $k
            $ng = Lerp 24 46 $k
            $nb = Lerp 40 68 $k
            $na = [Math]::Min($a, 214)
        } else {
            # Deep charcoal interior (#0B1220)
            $k = $t / 0.34
            $nr = Lerp 8 16 $k
            $ng = Lerp 12 24 $k
            $nb = Lerp 22 40 $k
            $na = [Math]::Min($a, 208)
        }
        $p[$i]   = Clamp-Byte $na
        $p[$i+1] = Clamp-Byte $nb
        $p[$i+2] = Clamp-Byte $ng
        $p[$i+3] = Clamp-Byte $nr
    }
}
Write-Ntt 'interface\UI\messagebox.ntt' $tex.Header $p $w $h

Write-Output "=== ALL 11 CLEAN MINIMAL GLASS .NTT FILES GENERATED ==="
