# Roda o jogo no PC com comandos do console dele e junta as cenas (o desenho do Vita) numa folha.
#   Test-Cenas.ps1 -Name tigre -Script '3020 playTigerNIS();','3100 !shot' -Seconds 63      (linhas "blank comando"; !shot grava uma cena, no maximo 12)
param([Parameter(Mandatory)][string]$Name, [string[]]$Script = @(), [int]$Seconds = 60, [string]$Pad = 'cidade', [string]$Extra = '--gfx 0 --native 1', [int]$Cols = 3, [int]$Div = 3, [switch]$KeepMemory)
$ErrorActionPreference = 'Stop'
$R = Split-Path $PSScriptRoot -Parent; $W = "$R\out\ps2rc\runs\$Name"; $d = "$R/out/ps2rc/disc".Replace('\', '/')
$iso = @(Get-ChildItem "$R\input\ps2" -Filter *.iso)[0].FullName.Replace('\', '/')
if ($Pad -eq 'cidade') { $Pad = '5-5.3:0008,7-7.3:4000,9-9.3:0008,11-11.3:4000,14-14.3:4000,16.5-16.8:4000,19-19.3:1000'; for ($k = 21; $k -lt 47; $k += 2) { $Pad += ",$k-$k.3:4000" } }
elseif ($Pad -eq 'titulo') { $Pad = '5-5.3:0008,7-7.3:4000,9-9.3:0008,11-11.3:4000' }
New-Item -ItemType Directory -Force "$W\card" | Out-Null
Get-ChildItem $W -Filter shot-* | Remove-Item -Confirm:$false
[IO.File]::WriteAllText("$W\script.txt", ($Script -join "`n") + "`n")
$env:SCAR_SCRIPT = "$W\script.txt".Replace('\', '/')
$a = "--elf `"$d/disc/SLUS_211.11`" --disc `"$d/disc`" --discmap `"$d/discmap.txt`" --disc-override `"DISC.ISO=$iso`" --log run.log --max-seconds $Seconds --memcard card --pad `"$Pad`" $Extra"
$x = Start-Process "$R\out\ps2rc\build-pc\ps2rc_host.exe" $a -WorkingDirectory $W -NoNewWindow -PassThru -RedirectStandardOutput "$W\saida.txt" -RedirectStandardError "$W\erros.txt"
$x | Wait-Process -Timeout ($Seconds + 40) -ErrorAction SilentlyContinue
if (-not $x.HasExited) { Stop-Process -Id $x.Id -Confirm:$false; "${Name}: encerrado depois do limite" }
Get-Content "$W\run.log" | Select-String '^SCRIPT|FATAL|not a mesh|not known|the most in a frame' | Select-Object -First 40 | ForEach-Object { "${Name}: " + $_.Line.Substring(0, [Math]::Min(190, $_.Line.Length)) }
$f = @(Get-ChildItem "$W\shot-*-scene.bin")
if ($f) { & "$R\out\ps2rc\ferramentas\room_view.exe" "$W\folha.png" $Cols $Div $f.FullName; "${Name}: $($f.Count) cenas em $W\folha.png" }
if (-not $KeepMemory) { Get-ChildItem $W -Filter shot-*-memory.bin | Remove-Item -Confirm:$false }
