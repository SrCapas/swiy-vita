# Junta as imagens de uma partida numa folha so.  uso: Show-Frames.ps1 <pasta frames> [-Last 12] [-Cols 3]
param([Parameter(Mandatory)][string]$Dir, [int]$Last = 12, [int]$Cols = 3, [int]$W = 430, [int]$H = 301)
Add-Type -AssemblyName System.Drawing
$n = @(Get-ChildItem $Dir -Filter *.bmp | Sort-Object Name | Select-Object -Last $Last)
if (-not $n) { throw "sem imagens em $Dir" }
$o = New-Object Drawing.Bitmap ($Cols * $W), ([int][Math]::Ceiling($n.Count / $Cols) * $H)
$g = [Drawing.Graphics]::FromImage($o); $font = New-Object Drawing.Font 'Arial', 9
for ($i = 0; $i -lt $n.Count; $i++) {
    $x = ($i % $Cols) * $W; $y = [Math]::Floor($i / $Cols) * $H
    $b = [Drawing.Image]::FromFile($n[$i].FullName)
    $g.DrawImage($b, $x, $y, $W - 3, $H - 3); $b.Dispose()
    $g.DrawString($n[$i].BaseName, $font, [Drawing.Brushes]::Yellow, $x + 3, $y + 3)
}
$g.Dispose(); $out = Join-Path (Split-Path $Dir -Parent) 'folha.png'; $o.Save($out); $o.Dispose(); $out