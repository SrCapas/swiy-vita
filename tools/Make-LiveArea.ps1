# Capa de teste com outra imagem; a dos VPKs e a de capa\. Para usar esta, passe -Destino capa.
# Capa e icone da tela inicial do Vita a partir de uma imagem da pessoa (fica em input\, nunca vai ao GitHub).
#   Make-LiveArea.ps1 -Imagem capa.png -Rosto 640,190,300      Rosto: x, y e lado do quadrado do icone, na imagem
param([Parameter(Mandatory)][string]$Imagem, [int[]]$Rosto = @(0, 0, 0), [string]$Destino = '')
$ErrorActionPreference = 'Stop'
$R = Split-Path $PSScriptRoot -Parent; if (-not $Destino) { $Destino = "$R\input\vita-capa" }
$py = "$R\toolchain\python\python.exe"; $u = New-Object Text.UTF8Encoding $false
Add-Type -AssemblyName System.Drawing
New-Item -ItemType Directory -Force "$Destino\livearea\contents" | Out-Null
$img = [Drawing.Image]::FromFile($Imagem)
if (-not $Rosto[2]) { $l = [Math]::Min($img.Width, $img.Height); $Rosto = @([int](($img.Width - $l) / 2), 0, $l) }
# recorta (x y largura altura da imagem) para w x h, ou encaixa inteira com o fundo da cor do canto
function Save([string]$saida, [int]$w, [int]$h, [double[]]$de) {
    $b = New-Object Drawing.Bitmap $w, $h, ([Drawing.Imaging.PixelFormat]::Format24bppRgb); $g = [Drawing.Graphics]::FromImage($b)
    $g.InterpolationMode = 'HighQualityBicubic'; $g.PixelOffsetMode = 'HighQuality'
    $g.DrawImage($img, (New-Object Drawing.RectangleF 0, 0, $w, $h), (New-Object Drawing.RectangleF $de[0], $de[1], $de[2], $de[3]), 'Pixel'); $g.Dispose()
    $d = $b.LockBits((New-Object Drawing.Rectangle 0, 0, $w, $h), 'ReadOnly', 'Format24bppRgb'); $raw = New-Object byte[] ($d.Stride * $h)
    [Runtime.InteropServices.Marshal]::Copy($d.Scan0, $raw, 0, $raw.Length); $b.UnlockBits($d); $b.Dispose()
    $rgb = New-Object byte[] ($w * $h * 3)
    for ($y = 0; $y -lt $h; $y++) { for ($x = 0; $x -lt $w; $x++) { $a = $y * $d.Stride + 3 * $x; $o = 3 * ($y * $w + $x); $rgb[$o] = $raw[$a + 2]; $rgb[$o + 1] = $raw[$a + 1]; $rgb[$o + 2] = $raw[$a] } }
    [IO.File]::WriteAllBytes("$Destino\tmp.rgb", $rgb)
    & $py "$PSScriptRoot\make_livearea.py" $saida $w $h "$Destino\tmp.rgb"; if ($LASTEXITCODE) { throw $saida }
    Remove-Item "$Destino\tmp.rgb" -Confirm:$false
}
function Fit([double]$forma) {                          # o maior pedaco da imagem com esta forma, a partir da esquerda (o titulo)
    $w = $img.Width; $h = $img.Height
    if ($w / $h -gt $forma) { $n = $h * $forma; return @(0, 0, $n, $h) }
    $n = $w / $forma; return @(0, (($h - $n) / 2), $w, $n)
}
Save "$Destino\icon0.png" 128 128 @($Rosto[0], $Rosto[1], $Rosto[2], $Rosto[2])
Save "$Destino\livearea\contents\bg.png" 840 500 (Fit (840 / 500))
Save "$Destino\livearea\contents\startup.png" 280 158 (Fit (280 / 158))
$img.Dispose()
[IO.File]::WriteAllText("$Destino\livearea\contents\template.xml", @"
<?xml version="1.0" encoding="utf-8"?>
<livearea style="a1" format-ver="01.00" content-rev="1">
  <livearea-background><image>bg.png</image></livearea-background>
  <gate><startup-image>startup.png</startup-image></gate>
</livearea>
"@.Replace("`r`n", "`n"), $u)
Get-ChildItem $Destino -Recurse -File | ForEach-Object { "$($_.Name) $($_.Length)" }