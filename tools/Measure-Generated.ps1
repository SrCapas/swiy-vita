<#
.SYNOPSIS
  Compila amostras do C++ gerado, em paralelo, e projeta tempo e tamanho do programa completo.
.DESCRIPTION
  Cada lote junta arquivos espacados por igual em uma so unidade, porque ler os cabecalhos domina o tempo.
  Nao compila register_functions.cpp. Resultados em build\sample.
#>
[CmdletBinding()]
param([int]$FilesPerBatch = 90, [string[]]$Opt = @('/O2', '/O1'))
$ErrorActionPreference = 'Stop'
$root = Split-Path $PSScriptRoot -Parent
$gen = Join-Path $root 'out\ps2\convert\generated'
$rt = Join-Path $root 'third_party\PS2Recomp\ps2xRuntime'
$x = Join-Path $root 'build\sample'
$null = New-Item -ItemType Directory -Force $x
Remove-Item "$x\s*.cpp", "$x\s*.obj", "$x\s*.log", "$x\s*.hdr" -ErrorAction SilentlyContinue

$files = @((New-Object IO.DirectoryInfo $gen).GetFiles('*.cpp') | Where-Object Name -ne 'register_functions.cpp' | Sort-Object Name)
$total = ($files | Measure-Object Length -Sum).Sum
$step = [math]::Floor($files.Count / $FilesPerBatch)
$pick = for ($n = 0; $n -lt $FilesPerBatch; $n++) { $files[$n * $step + [math]::Floor($step / 2)] }
$sampleBytes = ($pick | Measure-Object Length -Sum).Sum
$incFlags = (@($gen, "$rt\include", "$rt\src\lib", "$rt\src\lib\Kernel", "$root\third_party\PS2Recomp\ps2xIOP\include") | ForEach-Object { "/I`"$_`"" }) -join ' '
$vs = & 'C:\Program Files (x86)\Microsoft Visual Studio\Installer\vswhere.exe' -products * -latest -property installationPath
@('@set PATH=C:\Program Files (x86)\Microsoft Visual Studio\Installer;%PATH%',
  "@call `"$vs\VC\Auxiliary\Build\vcvars64.bat`" >nul", "cd /d `"$x`"",
  "cl /nologo /c /std:c++20 /EHsc /MD %2 /DNDEBUG /arch:AVX /bigobj $incFlags %1.cpp > %1.log 2>&1",
  "if exist %1.obj dumpbin /nologo /headers %1.obj > %1.hdr 2>&1") | Out-File "$x\one.cmd" -Encoding ascii

"gerado: $($files.Count) arquivos, $([math]::Round($total/1MB,1)) MB | amostra: $FilesPerBatch arquivos, $([math]::Round($sampleBytes/1KB)) KB"
$k = 0
$jobs = foreach ($o in $Opt) {
    $name = "s$k"; $k++
    [IO.File]::WriteAllLines("$x\$name.cpp", @($pick | ForEach-Object { "#include `"$($_.Name)`"" }))
    Start-Job -Name "$name $o" -ArgumentList $x, $name, $o -ScriptBlock {
        param($x, $name, $o)
        $sw = [Diagnostics.Stopwatch]::StartNew(); $null = cmd /c "$x\one.cmd $name $o" 2>$null
        $sw.Elapsed.TotalSeconds
    }
}
$null = $jobs | Wait-Job -Timeout 400
foreach ($j in $jobs) {
    $name, $o = $j.Name.Split(' ')
    if (-not (Test-Path "$x\$name.hdr")) {
        "$o : FALHOU ou passou do tempo ($($j.State))"
        Select-String -Path "$x\$name.log" -Pattern 'error' -ErrorAction SilentlyContinue | Select-Object -First 5 | ForEach-Object { $_.Line }
        continue
    }
    $text = [int64]0; $s = ''
    foreach ($l in [IO.File]::ReadLines("$x\$name.hdr")) {
        if ($l -match '^\s*(\.\S+) name') { $s = $Matches[1] }
        elseif ($s -like '.text*' -and $l -match '^\s*([0-9A-F]+) size of raw data') { $text += [Convert]::ToInt64($Matches[1], 16); $s = '' }
    }
    $sec = Receive-Job $j
    "$o : $([math]::Round($sec)) s | codigo x64 $([math]::Round($text/1KB)) KB | projecao total: $([math]::Round($total/$sampleBytes*$text/1MB)) MB"
}
$jobs | Stop-Job; $jobs | Remove-Job -Force
