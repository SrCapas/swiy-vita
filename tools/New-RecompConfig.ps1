<#
.SYNOPSIS
  Junta o mapa do Ghidra com os nomes do SDK achados pelo ps2_analyzer e gera a configuracao do PS2Recomp.
.DESCRIPTION
  Le out\ps2\ghidra e out\ps2\recomp, sem altera-los. Gera out\ps2\convert\functions.csv e game.toml.
.PARAMETER ExtraEntry
  Enderecos (hex) de codigo real que o Ghidra nao marcou.
#>
[CmdletBinding()]
param(
    [string]$Elf,
    [string[]]$ExtraEntry = @()
)
$ErrorActionPreference = 'Stop'
$root = Split-Path $PSScriptRoot -Parent
if (-not $Elf) { $Elf = Join-Path $root 'input\ps2\SLUS_211.11' }
$ps2 = Join-Path $root 'out\ps2'
$out = Join-Path $ps2 'convert'
$null = New-Item -ItemType Directory -Force $out

# Segmentos com conteudo no arquivo: nenhuma funcao pode atravessar o fim do seu segmento
$d = [IO.File]::ReadAllBytes($Elf)
$ph = [BitConverter]::ToInt32($d, 28); $phSize = [BitConverter]::ToUInt16($d, 42); $phNum = [BitConverter]::ToUInt16($d, 44)
$segs = for ($i = 0; $i -lt $phNum; $i++) {
    $p = $ph + $i * $phSize
    $v = [int64][BitConverter]::ToUInt32($d, $p + 8); $s = [int64][BitConverter]::ToUInt32($d, $p + 16)
    if ([BitConverter]::ToUInt32($d, $p) -eq 1 -and $s -gt 0) { [pscustomobject]@{ Start = $v; End = $v + $s } }
}

# 1) Mapa: corta o que passa do segmento
$lines = [IO.File]::ReadAllLines((Join-Path $ps2 'ghidra\functions.csv'))
$csv = New-Object 'Collections.Generic.List[string]'; $csv.Add($lines[0]); $cut = 0; $dropped = 0; $split = 0
$ownerEnd = [int64]0; $inner = New-Object 'Collections.Generic.List[string]'
$starts = New-Object 'Collections.Generic.HashSet[int64]'
foreach ($l in $lines | Select-Object -Skip 1) {
    $f = $l.Split(','); if ($f.Count -ne 4) { throw "Linha inesperada no mapa: $l" }
    $a = [Convert]::ToInt64($f[1], 16); $e = [Convert]::ToInt64($f[2], 16); $seg = $null
    foreach ($s in $segs) { if ($a -ge $s.Start -and $a -lt $s.End) { $seg = $s; break } }
    if (-not $seg) { $dropped++; continue }
    # Funcao com pedacos espalhados: End aponta para o ultimo pedaco, mas Size so conta o que e dela
    $size = [int64]$f[3]
    if ($size -ge 4 -and ($e - $a) -gt $size) {
        $e = $a + ($size - $size % 4); $split++
        $l = '{0},0x{1:X8},0x{2:X8},{3}' -f $f[0], $a, $e, ($e - $a)
    }
    if ($e -gt $seg.End) { $e = $seg.End; $cut++; $l = '{0},0x{1:X8},0x{2:X8},{3}' -f $f[0], $a, $e, ($e - $a) }
    # Rotulo dentro de uma funcao: vira entrada interna dela, em vez de copia separada do mesmo codigo
    if ($f[0] -match '^(entry_|caseD_|switchD|LAB_)') {
        if ($a -lt $ownerEnd) { $inner.Add(('entry_{0:x8}@0x{0:X8}' -f $a)); continue }
    } elseif ($e -gt $ownerEnd) { $ownerEnd = $e }
    $null = $starts.Add($a); $csv.Add($l)
}
$map = Join-Path $out 'functions.csv'
[IO.File]::WriteAllLines($map, $csv)

# 2) Stubs e entradas: seletores nome@0xENDERECO dos dois analisadores, sem repetir endereco
function Get-Selector([string]$File, [string]$Key) {
    $m = [regex]::Match([IO.File]::ReadAllText($File), "(?ms)^$Key\s*=\s*\[(.*?)^\]")
    if ($m.Success) { [regex]::Matches($m.Groups[1].Value, '"([^"]+@0x[0-9A-Fa-f]+)"') | ForEach-Object { $_.Groups[1].Value } }
}
$ana = Join-Path $ps2 'recomp\analyzer.toml'; $ghi = Join-Path $ps2 'ghidra\game.toml'
function Join-Selector([string[]]$Items, $Skip) {
    $seen = @{}
    foreach ($s in $Items) {
        if (-not $s) { continue }
        $k = [Convert]::ToInt64($s.Split('@')[1], 16)
        if ($seen.ContainsKey($k) -or ($Skip -and $Skip.ContainsKey($k))) { continue }
        $seen[$k] = $s
    }
    $seen
}
$stubs = Join-Selector (@(Get-Selector $ana 'stubs') + @(Get-Selector $ghi 'stubs')) $null
$list = Join-Path $root 'config\extra-entries.txt'
if (Test-Path $list) { $ExtraEntry += @(Get-Content $list | Where-Object { $_ -match '^[0-9A-Fa-f]+$' }) }
$extra = $ExtraEntry | ForEach-Object { 'sub_{0:X8}@0x{0:X8}' -f [Convert]::ToInt64($_, 16) }
$entries = Join-Selector (@(Get-Selector $ana 'entry_points') + @($extra) + $inner.ToArray()) $stubs
$noMap = @($stubs.Keys | Where-Object { -not $starts.Contains($_) }).Count

function ConvertTo-TomlList($Table) { ($Table.Keys | Sort-Object | ForEach-Object { "  `"$($Table[$_])`"," }) -join "`n" }
function ConvertTo-TomlPath([string]$P) { $P.Replace('\', '/') }
$toml = @"
# Gerado por tools\New-RecompConfig.ps1
[general]
input = "$(ConvertTo-TomlPath $Elf)"
output = "$(ConvertTo-TomlPath (Join-Path $out 'generated'))"
ghidra_output = "$(ConvertTo-TomlPath $map)"
single_file_output = false
low_memory_mode = true
output_worker_threads = 2
patch_syscalls = false
patch_cop0 = true
patch_cache = true
stubs = [
$(ConvertTo-TomlList $stubs)
]
entry_points = [
$(ConvertTo-TomlList $entries)
]
skip = []
"@
$cfg = Join-Path $out 'game.toml'
[IO.File]::WriteAllText($cfg, $toml)
"mapa: $($csv.Count - 1) registros | cortados no fim do segmento: $cut | fora de segmento: $dropped | com pedacos espalhados: $split | rotulos internos: $($inner.Count)"
"stubs: $($stubs.Count) (sem inicio correspondente no mapa: $noMap) | entradas extras: $($entries.Count)"
"config: $cfg"
