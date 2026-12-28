<#
.SYNOPSIS
  Monta o programa de PC (Build-Ps2rc.ps1 -Target pc), roda por -Seconds segundos e mostra um resumo curto.
.DESCRIPTION
  Limites que valem sempre: o processo e encerrado se passar de Seconds + 10 s ou se o registro passar de -MaxLogMB.
  Saida em <Work>\runs\try: run.log (registro), saida.txt e erros.txt.
  O codigo de saida e o do programa (124 = encerrado por tempo, 125 = encerrado pelo tamanho do registro, 1 = montagem falhou).
.PARAMETER Every
  Grava uma imagem a cada K quadros em <Work>\runs\try\frames (passa --frames e --frame-every; o pack precisa aceitar).
.PARAMETER Extra
  Argumentos a mais do programa, numa so linha. Exemplo: -Extra '--pad "5-5.2:4000" --verbose 1'
.PARAMETER Disc
  Pasta dos arquivos do disco. Padrao: PS2RC_DISC, [run] disc do pack ou a pasta "disc" ao lado do discmap.txt.
  Se o mapa usar DISC.ISO (a imagem inteira) e ela nao estiver nessa pasta, e lida da unica .iso de input\ps2.
#>
[CmdletBinding()]
param(
    [ValidateRange(1, 86400)][int]$Seconds = 40, [int]$Every = 0, [string]$Extra = '',
    [int]$MaxLogMB = 64, [int]$Jobs = 10, [switch]$NoBuild,
    [string]$Pack, [string]$BuildDir, [string]$Work, [string]$Disc
)
$ErrorActionPreference = 'Stop'
$R = Split-Path $PSScriptRoot -Parent
function Full([string]$p) { $ExecutionContext.SessionState.Path.GetUnresolvedProviderPathFromPSPath($p) }
function Fwd([string]$p) { $p.Replace('\', '/') }
if (-not $Pack) { $Pack = "$R\ps2rc-pack\SLUS-21111_v1.00" }
if (-not $Work) { $Work = if ($env:PS2RC_WORK) { $env:PS2RC_WORK } else { "$R\out\ps2rc" } }
if (-not $BuildDir) { $BuildDir = "$R\out\ps2rc\build-pc" }
$Pack = Full $Pack; $Work = Full $Work; $BuildDir = Full $BuildDir

if (-not $NoBuild) {
    & powershell.exe -NoProfile -ExecutionPolicy Bypass -File "$PSScriptRoot\Build-Ps2rc.ps1" -Target pc -Jobs $Jobs -Pack $Pack -BuildDir $BuildDir -Work $Work
    if ($LASTEXITCODE) { 'RESUMO: a montagem falhou; nada foi executado.'; exit 1 }
}
$exe = "$BuildDir\ps2rc_host.exe"
if (-not (Test-Path $exe)) { "RESUMO: nao existe $exe"; exit 1 }

$oldWork = $env:PS2RC_WORK; $oldLocal = $env:PS2RC_LOCAL
$env:PS2RC_WORK = $Work
if (-not $env:PS2RC_LOCAL) { $env:PS2RC_LOCAL = "$BuildDir\no-local.toml" }
$code = @'
import sys
sys.path.insert(0, sys.argv[1])
from ps2rc import pack
p = pack.load(sys.argv[2])
print(p.get('id.boot_elf'))
print(p.path('run.discmap') or '')
print(p.disc(required=False) or '')
for x in p.get('run.disc_override', []):
    k, q = x.split('=', 1)
    print(k + '=' + p.expand(q))
'@
$v = @(& "$R\toolchain\python\python.exe" -B -X utf8 -c $code "$BuildDir\core" $Pack)
$pyExit = $LASTEXITCODE
$env:PS2RC_WORK = $oldWork; $env:PS2RC_LOCAL = $oldLocal
if ($pyExit -or $v.Count -lt 3) { 'RESUMO: nao consegui ler o pack.toml'; exit 1 }
$boot = $v[0]; $map = $v[1]
if (-not $Disc) { $Disc = if ($v[2]) { $v[2] } elseif ($map) { "$(Split-Path $map)\disc" } else { "$Work\disc" } }
$Disc = Full $Disc
$elf = @("$Disc\$boot", "$R\input\ps2\$boot") | Where-Object { Test-Path $_ } | Select-Object -First 1
if (-not $elf) { "RESUMO: nao achei $boot em $Disc nem em input\ps2"; exit 1 }
if (-not (Test-Path $map)) { "RESUMO: falta o mapa do disco $map (tools\ps2rc_disc_map.py)"; exit 1 }

$out = "$Work\runs\try"
[void](New-Item -ItemType Directory -Force $out)
$log = "$out\run.log"
foreach ($f in 'run.log', 'saida.txt', 'erros.txt') { if (Test-Path "$out\$f") { Remove-Item -Confirm:$false "$out\$f" } }
# o programa procura iso_meta.bin depois da ultima "/": caminhos com barras normais
$a = "--elf `"$(Fwd $elf)`" --disc `"$(Fwd $Disc)`" --discmap `"$(Fwd $map)`" --log `"$(Fwd $log)`" --max-seconds $Seconds"
$over = @($v | Select-Object -Skip 3)
if ([IO.File]::ReadAllText($map) -cmatch '(?m) DISC\.ISO\r?$' -and -not (Test-Path "$Disc\DISC.ISO") -and -not @($over | Where-Object { $_ -clike 'DISC.ISO=*' }).Count) {
    $iso = @(Get-ChildItem "$R\input\ps2\*.iso")
    if ($iso.Count -ne 1) { "RESUMO: o mapa usa DISC.ISO, que nao esta em $Disc, e ha $($iso.Count) arquivos .iso em input\ps2 (1 esperado)"; exit 1 }
    $over += "DISC.ISO=$($iso[0].FullName)"
}
foreach ($o in $over) { $a += " --disc-override `"$(Fwd $o)`"" }
if ($Every -gt 0) {
    $fr = "$out\frames"
    if (Test-Path $fr) { Get-ChildItem $fr -File | Remove-Item -Confirm:$false }
    [void](New-Item -ItemType Directory -Force $fr)
    $a += " --frames `"$(Fwd $fr)`" --frame-every $Every"
}
if ($Extra) { $a += " $Extra" }

"executando: ps2rc_host.exe $a"
$t = [Diagnostics.Stopwatch]::StartNew()
$p = Start-Process -FilePath $exe -ArgumentList $a -WorkingDirectory $out -NoNewWindow -PassThru -RedirectStandardOutput "$out\saida.txt" -RedirectStandardError "$out\erros.txt"
[void]$p.Handle                                              # sem isto o ExitCode vem vazio
$killed = ''
try {
    while (-not $p.WaitForExit(100)) {
        $size = 0
        foreach ($f in 'run.log', 'saida.txt', 'erros.txt') { $i = New-Object IO.FileInfo "$out\$f"; if ($i.Exists) { $size += $i.Length } }
        if ($size -gt $MaxLogMB * 1MB) { $killed = "registro acima de $MaxLogMB MB"; $rc = 125 }
        elseif ($t.Elapsed.TotalSeconds -gt $Seconds + 10) { $killed = "passou de $($Seconds + 10) s sem terminar sozinho"; $rc = 124 }
        if ($killed) { try { $p.Kill() } catch {}; $p.WaitForExit(); break }
    }
} finally { if (-not $p.HasExited) { try { $p.Kill() } catch {} } }
if (-not $killed) { $rc = $p.ExitCode }

$means = @{ 0 = 'terminou sozinho ou chegou a um limite pedido'; 2 = 'argumento invalido'; 3 = 'erro fatal do programa convertido'; 4 = 'arquivo ou memoria'
    6 = 'falha do processo (sinal)'; 7 = 'vigia: codigo preso'; 70 = 'camada do Windows' }
$m = if ($killed) { "ENCERRADO: $killed (o fim do registro pode faltar)" } elseif ($means.ContainsKey($rc)) { $means[$rc] } else { 'codigo sem descricao' }
$first = $null; $end = $null; $before = $null; $n = 0
$tail = New-Object Collections.Queue
if (Test-Path $log) {
    foreach ($l in [IO.File]::ReadLines($log)) {
        $n++
        if (-not $first -and $l -cmatch '^(FATAL|HOST SIGNAL|WATCHDOG|WINLAYER)|cannot (load|initialise|allocate)') { $first = "linha ${n}: $l" }
        if (-not $end) {                                     # o relatorio final vem depois; interessa o que houve antes dele
            if ($l -clike '==== end of run:*') { $end = $l; continue }
            $tail.Enqueue($l); if ($tail.Count -gt 12) { [void]$tail.Dequeue() }
        }
    }
}
$err = @(if (Test-Path "$out\erros.txt") { Get-Content "$out\erros.txt" -TotalCount 5 })
''
'================ RESUMO'
"saida: codigo $rc - $m; $([math]::Round($t.Elapsed.TotalSeconds, 1)) s; registro de $n linhas em $log"
if ($end) { "fim: $end" }
"primeira linha fatal: $(if ($first) { $first } else { 'nenhuma' })"
if ($err.Count) { 'erros.txt:'; $err | ForEach-Object { "  $_" } }
if ($Every -gt 0) { "imagens: $(@(Get-ChildItem "$out\frames" -File).Count) arquivos em $out\frames" }
'ultimas linhas antes do relatorio final:'
$tail | ForEach-Object { "  $(if ($_.Length -gt 200) { $_.Substring(0, 200) + '...' } else { $_ })" }
exit $rc
