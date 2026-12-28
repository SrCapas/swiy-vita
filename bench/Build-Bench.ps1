<#
.SYNOPSIS
  Compila o teste de velocidade. -Target pc confere os resultados aqui; -Target vita gera out\bench\ps2bench.vpk.
#>
param([ValidateSet('pc', 'vita')][string]$Target = 'pc')
$ErrorActionPreference = 'Stop'
$root = Split-Path $PSScriptRoot -Parent
$b = "$root\build\bench"; $gen = "$b\generated"; $rt = "$root\third_party\PS2Recomp\ps2xRuntime"
if (-not (Test-Path "$gen\register_functions.cpp")) { throw 'Rode antes bench\New-BenchElf.ps1' }
$srcs = @((New-Object IO.DirectoryInfo $gen).GetFiles('bench_*.cpp') | Sort-Object Name | ForEach-Object Name) + 'register_functions.cpp'
# os cabecalhos gerados redeclaram R5900Context/PS2Runtime; dentro do namespace isso criaria tipos novos
$decl = foreach ($h in 'ps2_recompiled_functions.h', 'ps2_recompiled_stubs.h') {
    $ls = [IO.File]::ReadAllLines("$gen\$h"); $ls | Where-Object { $_ -match '^#ifndef (\w+)' } | Select-Object -First 1 | ForEach-Object { $_ -replace '#ifndef', '#define' }
    $ls | Where-Object { $_ -match '^void \w+\(' }
}
[IO.File]::WriteAllLines("$b\bench_all.inc", @($decl) + @($srcs | ForEach-Object { "#include `"$_`"" }))
$o = "$b\$Target"; $null = New-Item -ItemType Directory -Force $o
$inc = @("$root\third_party\sse2neon", $PSScriptRoot, $b, $gen, "$rt\include", "$rt\src\lib", "$rt\src\lib\Kernel", "$root\third_party\PS2Recomp\ps2xIOP\include")
$units = @(@('normal', 'bench_kernels.cpp', 'gen_normal'), @('fast', 'bench_kernels.cpp', 'gen_fast'), @('core', 'bench_core.cpp', ''), @('main', "main_$Target.cpp", ''))

if ($Target -eq 'pc') {
    $vs = & 'C:\Program Files (x86)\Microsoft Visual Studio\Installer\vswhere.exe' -products * -latest -property installationPath
    $i = ($inc | ForEach-Object { "/I`"$_`"" }) -join ' '
    $objs = ($units | ForEach-Object { "$($_[0]).obj" }) -join ' '
    $head = @('@set PATH=C:\Program Files (x86)\Microsoft Visual Studio\Installer;%PATH%', "@call `"$vs\VC\Auxiliary\Build\vcvars64.bat`" >nul", "@cd /d `"$o`"")
    $cmds = foreach ($u in $units) { , ($head + "@cl /nologo /c /std:c++20 /EHsc /MD /O2 $(if ($u[0] -eq 'fast') { '/DPS2X_FAST_FLOAT=1' }) /DNDEBUG /arch:AVX /bigobj $(if ($u[2]) { "/DGEN_NS=$($u[2])" }) $i `"$PSScriptRoot\$($u[1])`" /Fo:$($u[0]).obj") }
    $link = $head + "@link /nologo $objs /OUT:bench.exe"
} else {
    $sdk = "$root\toolchain\vitasdk\vitasdk"; $env:VITASDK = $sdk; $env:PATH = "$sdk\bin;$env:PATH"
    # fonte: caracteres 32..126 desenhados em 12x24
    Add-Type -AssemblyName System.Drawing
    $font = New-Object Drawing.Font 'Consolas', 20, ([Drawing.FontStyle]::Regular), ([Drawing.GraphicsUnit]::Pixel)
    $fmt = [Drawing.StringFormat]::GenericTypographic
    $lines = @('#pragma once', '#include <cstdint>', 'static const uint16_t kFont[95][24] = {')
    for ($c = 32; $c -le 126; $c++) {
        $bmp = New-Object Drawing.Bitmap 12, 24; $g = [Drawing.Graphics]::FromImage($bmp)
        $g.TextRenderingHint = 'SingleBitPerPixelGridFit'; $g.Clear([Drawing.Color]::Black); $g.DrawString([string][char]$c, $font, [Drawing.Brushes]::White, 0, 0, $fmt)
        $r = for ($y = 0; $y -lt 24; $y++) { $v = 0; for ($x = 0; $x -lt 12; $x++) { if ($bmp.GetPixel($x, $y).R -gt 127) { $v = $v -bor (0x800 -shr $x) } }; $v }
        $lines += '{' + ($r -join ',') + '},'; $g.Dispose(); $bmp.Dispose()
    }
    [IO.File]::WriteAllLines("$b\font.h", $lines + '};')
    $i = ($inc | ForEach-Object { '-I"{0}"' -f ($_ -replace '\\', '/') }) -join ' '
    $objs = ($units | ForEach-Object { "$($_[0]).o" }) -join ' '
    $flags = '-c -std=gnu++20 -mcpu=cortex-a9 -mfpu=neon -mfloat-abi=hard -mthumb -ffp-contract=off -ffunction-sections -DNDEBUG -DUSE_SSE2NEON -DSSE2NEON_ALLOC_DEFINED -DPLATFORM_VITA -w'
    $cmds = foreach ($u in $units) { , @("@cd /d `"$o`"", "@arm-vita-eabi-g++ $flags -O2 $(if ($u[0] -eq 'fast') { '-DPS2X_FAST_FLOAT=1' }) $(if ($u[2]) { "-DGEN_NS=$($u[2])" }) $i `"$($PSScriptRoot -replace '\\','/')/$($u[1])`" -o $($u[0]).o") }
    $link = @("@cd /d `"$o`"", "@arm-vita-eabi-g++ -Wl,-q -Wl,--gc-sections $objs -o bench.elf -lSceDisplay_stub -lSceCtrl_stub -lScePower_stub -lSceSysmem_stub -lSceLibKernel_stub -lSceKernelThreadMgr_stub -lSceProcessmgr_stub -lSceIofilemgr_stub || exit /b 1",
        '@vita-elf-create bench.elf bench.velf || exit /b 1', '@vita-make-fself -c bench.velf eboot.bin || exit /b 1',
        '@vita-mksfoex -s TITLE_ID=PSBT00001 -s APP_VER=01.00 "Teste PS2 no Vita" param.sfo || exit /b 1',
        '@vita-pack-vpk -s param.sfo -b eboot.bin ps2bench.vpk || exit /b 1')
}
Get-ChildItem $o -File | Remove-Item -Force
# as duas unidades grandes primeiro, juntas; as pequenas em seguida
foreach ($pair in @(@(0, 1), @(2, 3))) {
    $jobs = foreach ($n in $pair) {
        $cmds[$n] | Out-File "$o\c$n.cmd" -Encoding ascii
        Start-Job -ArgumentList "$o\c$n.cmd", "$o\c$n.log" -ScriptBlock { param($c, $l) cmd /c "`"$c`" > `"$l`" 2>&1"; $LASTEXITCODE }
    }
    $null = $jobs | Wait-Job; $codes = @($jobs | Receive-Job); $jobs | Remove-Job
    if ($codes -ne 0) { foreach ($n in $pair) { Select-String "$o\c$n.log" -Pattern 'error' | Select-Object -First 8 | ForEach-Object { $_.Line } }; throw 'Falha na compilacao' }
}
$link | Out-File "$o\link.cmd" -Encoding ascii
cmd /c "`"$o\link.cmd`" > `"$o\link.log`" 2>&1"
if ($LASTEXITCODE) { Get-Content "$o\link.log" -TotalCount 25; throw 'Falha na ligacao' }
if ($Target -eq 'pc') { & "$o\bench.exe"; "codigo=$LASTEXITCODE" }
else { $null = New-Item -ItemType Directory -Force "$root\out\bench"; Copy-Item "$o\ps2bench.vpk" "$root\out\bench\" -Force; Get-Item "$root\out\bench\ps2bench.vpk" | ForEach-Object { "$($_.FullName) $([math]::Round($_.Length/1KB)) KB" } }
