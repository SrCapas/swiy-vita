<#
.SYNOPSIS
  Compila uma amostra do C++ gerado com o compilador do Vita e projeta o tamanho do codigo completo.
.DESCRIPTION
  Mesma amostra (arquivos espacados por igual) em varias opcoes, duas compilacoes por vez. Resultados em build\sample-vita-<Files>.
#>
[CmdletBinding()]
param([int]$Files = 60, [string[]]$Opt = @('-O2 -marm', '-O2 -mthumb', '-Os -mthumb'))
$ErrorActionPreference = 'Stop'
$root = Split-Path $PSScriptRoot -Parent
$sdk = "$root\toolchain\vitasdk\vitasdk"
$gen = "$root\out\ps2\convert\generated"; $rt = "$root\third_party\PS2Recomp\ps2xRuntime"
$x = "$root\build\sample-vita-$Files"; $null = New-Item -ItemType Directory -Force $x
Remove-Item "$x\s*.*" -ErrorAction SilentlyContinue
$all = @((New-Object IO.DirectoryInfo $gen).GetFiles('*.cpp') | Where-Object Name -ne 'register_functions.cpp' | Sort-Object Name)
$total = ($all | Measure-Object Length -Sum).Sum
$step = [math]::Floor($all.Count / $Files)
$pick = for ($n = 0; $n -lt $Files; $n++) { $all[$n * $step + [math]::Floor($step / 2)] }
$bytes = ($pick | Measure-Object Length -Sum).Sum
[IO.File]::WriteAllLines("$x\sample.cpp", @($pick | ForEach-Object { "#include `"$($_.Name)`"" }))
$inc = @("$root\third_party\sse2neon", $gen, "$rt\include", "$rt\src\lib", "$rt\src\lib\Kernel", "$root\third_party\PS2Recomp\ps2xIOP\include") |
    ForEach-Object { '-I"{0}"' -f ($_ -replace '\\', '/') }
"amostra: $Files arquivos, $([math]::Round($bytes/1KB)) KB de $([math]::Round($total/1MB)) MB"
$k = 0
$items = @(foreach ($o in $Opt) { [pscustomobject]@{ id = "s$k"; opt = $o }; $k++ })
for ($n = 0; $n -lt $items.Count; $n += 2) {   # duas por vez: PC de 2 nucleos e 8 GB
    $jobs = foreach ($i in $items[$n..([math]::Min($n + 1, $items.Count - 1))]) {
        $rsp = @("$($i.opt) -c -std=gnu++20 -mcpu=cortex-a9 -mfpu=neon -mfloat-abi=hard -DNDEBUG -DUSE_SSE2NEON -DSSE2NEON_ALLOC_DEFINED -DPLATFORM_VITA -w") + $inc +
            @("`"$($x -replace '\\','/')/sample.cpp`" -o `"$($x -replace '\\','/')/$($i.id).o`"")
        [IO.File]::WriteAllLines("$x\$($i.id).rsp", $rsp)
        Start-Job -Name $i.id -ArgumentList $x, $sdk, $i.id -ScriptBlock {
            param($x, $sdk, $id)
            $sw = [Diagnostics.Stopwatch]::StartNew()
            cmd /c "`"$sdk\bin\arm-vita-eabi-g++.exe`" @`"$x\$id.rsp`" > `"$x\$id.log`" 2>&1"
            [math]::Round($sw.Elapsed.TotalSeconds)
        }
    }
    $null = $jobs | Wait-Job -Timeout 300
    foreach ($j in $jobs) {
        $o = ($items | Where-Object id -eq $j.Name).opt
        if ($j.State -ne 'Completed' -or -not (Test-Path "$x\$($j.Name).o")) {
            "$o : FALHOU ou passou do tempo ($($j.State))"
            Select-String "$x\$($j.Name).log" -Pattern 'error' | Select-Object -First 8 | ForEach-Object { $_.Line.Substring(0, [math]::Min(300, $_.Line.Length)) }
            continue
        }
        $f = (& "$sdk\bin\arm-vita-eabi-size.exe" "$x\$($j.Name).o")[1].Trim() -split '\s+'
        "$o : $(Receive-Job $j) s | codigo ARM $([math]::Round($f[0]/1KB)) KB | projecao total: $([math]::Round($total/$bytes*$f[0]/1MB)) MB"
    }
    $jobs | Stop-Job; $jobs | Remove-Job -Force
}
