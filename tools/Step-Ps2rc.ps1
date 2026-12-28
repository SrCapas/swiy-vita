# Um ciclo de trabalho: gera e confere os ganchos, monta para Windows e abre o jogo. Para na primeira falha.
param([int]$Seconds = 20, [int]$Every = 60, [int]$Jobs = 11, [int]$Lines = 60, [string]$Extra = '', [string]$Hide = 'ALIAS|^overlay|^loaded|iRotateThreadReadyQueue')
$ErrorActionPreference = 'Stop'
$env:PYTHONDONTWRITEBYTECODE = '1'
$R = Split-Path $PSScriptRoot -Parent
$P = "$R\ps2rc-pack\SLUS-21111_v1.00"; $W = "$R\out\ps2rc"; $C = "$R\third_party\ffxii-vita-ref\PS2RC-Vita-custom"
$py = "$R\toolchain\python\python.exe"
& $py "$PSScriptRoot\ps2rc_hooks.py" "$W\sce_matches.json" "$W\core_names.txt" "$W\functions.pkl" $C "$P\hooks_extra.def" "$P\hooks.def" | Out-Null
if ($LASTEXITCODE) { throw 'gerador de ganchos falhou' }
$h = & $py "$PSScriptRoot\ps2rc_hooks_check.py" "$P\hooks.def" "$W\functions.pkl" $C "$R\src"
if ($LASTEXITCODE) { $h; throw 'ganchos nao conferem' }
$h[0]
$ps = @('-NoProfile', '-ExecutionPolicy', 'Bypass', '-File')
$b = & powershell @ps "$PSScriptRoot\Build-Ps2rc.ps1" -Target pc -Jobs $Jobs
if ($LASTEXITCODE) { $b | Select-Object -Last 40; throw 'montagem falhou' }
$b | Select-Object -Last 1
$a = @('-Seconds', $Seconds, '-NoBuild'); if ($Every) { $a += @('-Every', $Every) }; if ($Extra) { $a += @('-Extra', $Extra) }
$t = & powershell @ps "$PSScriptRoot\Try-Ps2rc.ps1" @a
$t | Select-String -Pattern 'RESUMO' -Context 0, 5 | ForEach-Object { $_.Context.PostContext }
$fim = $false
$log = foreach ($l in [IO.File]::ReadLines("$W\runs\try\run.log")) { if ($l -match '^last \d+ hooked') { break }; if ($l -notmatch $Hide) { $l.Substring(0, [Math]::Min(190, $l.Length)) } }
"--- registro (ultimas $Lines linhas antes do relatorio)"
$log | Select-Object -Last $Lines