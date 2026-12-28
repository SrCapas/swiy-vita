<#
.SYNOPSIS
  Importa o executavel de PS2 no Ghidra (sem interface), analisa e exporta o mapa para o PS2Recomp.
.PARAMETER Smoke
  Ensaio rapido: importa e exporta sem analisar, em um projeto separado.
.PARAMETER ExportOnly
  Reexporta de um projeto ja analisado, sem repetir a analise.
.NOTES
  Resultados em out\ps2\ghidra (ou out\ps2\ghidra-smoke). O projeto do Ghidra fica em build\ghidra.
#>
[CmdletBinding()]
param(
    [string]$Elf,
    [string]$MaxMem = '2G',
    [int]$MaxCpu = 2,
    [switch]$Smoke,
    [switch]$ExportOnly
)
$ErrorActionPreference = 'Stop'
$root = Split-Path $PSScriptRoot -Parent
if (-not $Elf) { $Elf = Join-Path $root 'input\ps2\SLUS_211.11' }
$name = if ($Smoke) { 'smoke' } else { 'main' }
$out = Join-Path $root $(if ($Smoke) { 'out\ps2\ghidra-smoke' } else { 'out\ps2\ghidra' })
$proj = Join-Path $root 'build\ghidra'
$scripts = Join-Path $root 'third_party\PS2Recomp\ps2xRecomp\tools\ghidra'
$null = New-Item -ItemType Directory -Force $out, $proj

# O Ghidra 12.2 exige Java 25 ou mais novo
$jdk = (Get-ChildItem (Join-Path $root 'toolchain\jdk25') -Directory | Select-Object -First 1).FullName
$env:JAVA_HOME = $jdk
$env:PATH = "$jdk\bin;$env:PATH"
$env:GHIDRA_HEADLESS_MAXMEM = $MaxMem
# Configuracao, cache e temporarios dentro do projeto: em %APPDATA% o cache de scripts (OSGi) falhou
$user = Join-Path $root 'build\ghidra-user'
$opts = foreach ($d in 'settings', 'cache', 'temp') {
    $null = New-Item -ItemType Directory -Force (Join-Path $user $d)
    "-Dapplication.${d}dir=$(Join-Path $user $d)"
}
$env:JAVA_TOOL_OPTIONS = $opts -join ' '
$headless = (Get-ChildItem (Join-Path $root 'toolchain\ghidra') -Recurse -Filter analyzeHeadless.bat | Select-Object -First 1).FullName

if (-not $ExportOnly -and -not $Smoke -and (Test-Path (Join-Path $proj "$name.gpr"))) {
    throw "Ja existe um projeto em $proj. Use -ExportOnly para reexportar, para nao perder a analise."
}

# O askFile do modo sem interface recebe os caminhos como argumentos do script
$toml = Join-Path $out 'game.toml'; $csv = Join-Path $out 'functions.csv'
foreach ($f in $toml, $csv) { if (-not (Test-Path $f)) { $null = New-Item -ItemType File $f } }

$a = @($proj, $name)
if ($ExportOnly) { $a += '-process', (Split-Path $Elf -Leaf), '-noanalysis' }
else {
    $a += '-import', $Elf, '-processor', 'r5900:LE:32:default', '-cspec', 'default'
    if ($Smoke) { $a += '-noanalysis', '-overwrite' }
}
$a += '-scriptPath', $scripts, '-postScript', 'ExportPS2Functions.java', $toml, $csv, '-max-cpu', "$MaxCpu", '-log', (Join-Path $out 'ghidra.log')

$sw = [Diagnostics.Stopwatch]::StartNew()
& $headless @a
$code = $LASTEXITCODE
"codigo=$code tempo=$([math]::Round($sw.Elapsed.TotalMinutes, 1)) min"
foreach ($f in $toml, $csv) { "$f $((Get-Item $f).Length) bytes" }
if ($code -or (Get-Item $csv).Length -eq 0) { throw 'O Ghidra nao gerou o mapa. Veja o log.' }
