<#
.SYNOPSIS
  Compila a mesma amostra em quatro variantes (/O1) e compara o tamanho do codigo. Nao altera o codigo gerado.
#>
param([int]$Files = 60)
$ErrorActionPreference = 'Stop'
$root = Split-Path (Split-Path $PSScriptRoot -Parent) -Parent
$gen = "$root\out\ps2\convert\generated"; $rt = "$root\third_party\PS2Recomp\ps2xRuntime"
$x = "$root\build\variants"; $null = New-Item -ItemType Directory -Force $x, "$x\nopc"
Remove-Item "$x\v*.*", "$x\nopc\*.cpp" -ErrorAction SilentlyContinue
$all = @((New-Object IO.DirectoryInfo $gen).GetFiles('*.cpp') | Where-Object Name -ne 'register_functions.cpp' | Sort-Object Name)
$total = ($all | Measure-Object Length -Sum).Sum
$step = [math]::Floor($all.Count / $Files)
$pick = for ($n = 0; $n -lt $Files; $n++) { $all[$n * $step + [math]::Floor($step / 2)] }
$bytes = ($pick | Measure-Object Length -Sum).Sum
# nopc: tira a gravacao de ctx->pc logo antes de um acesso comum a memoria (so para medir o limite do ganho)
foreach ($f in $pick) {
    $t = [IO.File]::ReadAllText($f.FullName)
    [IO.File]::WriteAllText("$x\nopc\$($f.Name)", [regex]::Replace($t, '(?m)^    ctx->pc = 0x[0-9a-f]+u;\r?\n(?=[^\r\n]*\b(READ|WRITE)\d+\()', ''))
}
$inc = (@($gen, "$rt\include", "$rt\src\lib", "$rt\src\lib\Kernel", "$root\third_party\PS2Recomp\ps2xIOP\include", $PSScriptRoot) | ForEach-Object { "/I`"$_`"" }) -join ' '
$vs = & 'C:\Program Files (x86)\Microsoft Visual Studio\Installer\vswhere.exe' -products * -latest -property installationPath
@('@set PATH=C:\Program Files (x86)\Microsoft Visual Studio\Installer;%PATH%', "@call `"$vs\VC\Auxiliary\Build\vcvars64.bat`" >nul", "cd /d `"$x`"",
  "cl /nologo /c /std:c++20 /EHsc /MD /O1 /DNDEBUG /arch:AVX /bigobj $inc %1.cpp > %1.log 2>&1",
  'if exist %1.obj dumpbin /nologo /headers %1.obj > %1.hdr 2>&1') | Out-File "$x\one.cmd" -Encoding ascii
$variants = @(
    @('v0', 'original', 0, $gen), @('v1', 'caminho raro fora', 1, $gen),
    @('v2', 'acesso inteiro fora', 2, $gen), @('v3', 'caminho raro fora + sem ctx->pc antes de memoria', 1, "$x\nopc"))
"amostra: $Files arquivos, $([math]::Round($bytes/1KB)) KB de $([math]::Round($total/1MB)) MB"
foreach ($pair in @(@(0, 1), @(2, 3))) {   # duas por vez: PC de 2 nucleos e 8 GB
    $jobs = foreach ($n in $pair) {
        $id, $null, $mode, $dir = $variants[$n]
        $src = @(); if ($mode) { $src += "#define MEM_MODE $mode"; $src += '#include "mem_outline.h"' }
        $src += $pick | ForEach-Object { "#include `"$(($dir -replace '\\','/'))/$($_.Name)`"" }
        [IO.File]::WriteAllLines("$x\$id.cpp", $src)
        Start-Job -ArgumentList $x, $id -ScriptBlock { param($x, $id) $null = cmd /c "$x\one.cmd $id" 2>$null }
    }
    $null = $jobs | Wait-Job -Timeout 300; $jobs | Stop-Job; $jobs | Remove-Job -Force
}
foreach ($v in $variants) {
    $id = $v[0]
    if (-not (Test-Path "$x\$id.hdr")) { "$($v[1]): FALHOU"; Select-String "$x\$id.log" -Pattern 'error' | Select-Object -First 4 | ForEach-Object { $_.Line }; continue }
    $text = [int64]0; $s = ''
    foreach ($l in [IO.File]::ReadLines("$x\$id.hdr")) {
        if ($l -match '^\s*(\.\S+) name') { $s = $Matches[1] }
        elseif ($s -like '.text*' -and $l -match '^\s*([0-9A-F]+) size of raw data') { $text += [Convert]::ToInt64($Matches[1], 16); $s = '' }
    }
    "$($v[1]): $([math]::Round($text/1KB)) KB -> projecao $([math]::Round($total/$bytes*$text/1MB)) MB"
}
