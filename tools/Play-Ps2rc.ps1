# Abre o jogo no PC com um roteiro de botoes e memory card, e junta as imagens numa folha.
#   Play-Ps2rc.ps1 -Name x -Pad "14-14.3:4000" -From 980 -Every 60 -Seconds 45      (varios nomes podem rodar ao mesmo tempo)
# A abertura (videos) e pulada sozinha. Botoes: 4000 X, 2000 circulo, 8000 quadrado, 1000 triangulo, 0008 START, 0010 cima, 0040 baixo.
param([string]$Name = 'play', [string]$Pad = '', [switch]$NoSkip, [int]$From = 900, [int]$Every = 60, [int]$Window = 4, [int]$Seconds = 45, [int]$Last = 15,
      [string]$Extra = '', [string]$Build = 'build-pc')
$ErrorActionPreference = 'Stop'
$R = Split-Path $PSScriptRoot -Parent; $W = "$R\out\ps2rc\runs\$Name"; $d = "$R/out/ps2rc/disc".Replace('\', '/')
$iso = @(Get-ChildItem "$R\input\ps2" -Filter *.iso); if ($iso.Count -ne 1) { throw 'preciso de uma unica ISO em input\ps2' }
New-Item -ItemType Directory -Force "$W\frames", "$W\card" | Out-Null
Get-ChildItem "$W\frames" -Filter f*.bmp | Remove-Item -Confirm:$false
$p = (@(if (-not $NoSkip) { '5-5.3:0008,7-7.3:4000,9-9.3:0008,11-11.3:4000' }) + @($Pad | Where-Object { $_ })) -join ','
$a = "--elf `"$d/disc/SLUS_211.11`" --disc `"$d/disc`" --discmap `"$d/discmap.txt`" --disc-override `"DISC.ISO=$($iso[0].FullName.Replace('\', '/'))`" " +
     "--log run.log --max-seconds $Seconds --memcard card --pad `"$p`" --frames frames --frame-every $Every --draw-from $From --draw-window $Window $Extra"
$x = Start-Process "$R\out\ps2rc\$Build\ps2rc_host.exe" $a -WorkingDirectory $W -NoNewWindow -PassThru -RedirectStandardOutput "$W\saida.txt" -RedirectStandardError "$W\erros.txt"
$x | Wait-Process -Timeout ($Seconds + 12) -ErrorAction SilentlyContinue
if (-not $x.HasExited) { Stop-Process -Id $x.Id -Confirm:$false; "${Name}: encerrado depois do limite" }
Get-Content "$W\run.log" | Select-String '^frame|FATAL|MILESTONE overlay|memcard|end of run|sceMc|longest' | Select-Object -Last 10 | ForEach-Object { "${Name}: " + $_.Line.Substring(0, [Math]::Min(160, $_.Line.Length)) }
& "$PSScriptRoot\Show-Frames.ps1" "$W\frames" -Last $Last
