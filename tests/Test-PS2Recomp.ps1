# Roda em paralelo todas as suites do PS2Recomp. Compile antes com tools\Build-PS2Recomp.ps1.
# Nao altera o codigo do PS2Recomp. Logs em build\test-logs.
$ErrorActionPreference = 'Stop'
$root = Split-Path $PSScriptRoot -Parent
$logs = Join-Path $root 'build\test-logs'
$null = New-Item -ItemType Directory -Force $logs

$main = Start-Job -Name 'principal' -ArgumentList $root, $logs -ScriptBlock {
    param($root, $logs)
    Set-Location "$root\build\ps2recomp-win\ps2xTest"
    cmd /c ".\ps2x_tests.exe > `"$logs\principal.log`" 2>&1"
    $code = $LASTEXITCODE
    Select-String -Path "$logs\principal.log" -Pattern '(Total Tests|Passed|Failed): \d+' | ForEach-Object { $_.Line }
    "codigo=$code"
}
$cache = Start-Job -Name 'cache-gs' -ArgumentList $root, $logs -ScriptBlock {
    param($root, $logs)
    $ctest = (Get-ChildItem "$root\toolchain\cmake" -Recurse -Filter ctest.exe | Select-Object -First 1).FullName
    cmd /c "`"$ctest`" --test-dir `"$root\build\ps2recomp-win\ps2xTest\gs_cache`" --output-on-failure --timeout 60 -j 2 > `"$logs\cache-gs.log`" 2>&1"
    $code = $LASTEXITCODE
    Select-String -Path "$logs\cache-gs.log" -Pattern 'tests passed|^FAIL|\(Failed\)|Not Run' | ForEach-Object { $_.Line }
    "codigo=$code"
}
$iop = Start-Job -Name 'iop' -ArgumentList $root, $logs -ScriptBlock {
    param($root, $logs)
    $src = "$root\third_party\PS2Recomp\ps2xIOP"; $b = "$root\build\ps2iop-tests"
    $cm = (Get-ChildItem "$root\toolchain\cmake" -Recurse -Filter cmake.exe | Select-Object -First 1).DirectoryName
    $env:PATH = "$cm;$root\toolchain\ninja;C:\Program Files (x86)\Microsoft Visual Studio\Installer;$env:PATH"
    Remove-Item env:VITASDK -ErrorAction SilentlyContinue
    $vs = & vswhere.exe -products * -latest -property installationPath
    $null = New-Item -ItemType Directory -Force $b
    # iop_import_tests usa localtime_r (POSIX); o MSVC so tem localtime_s, com os argumentos invertidos
    @('#pragma once', '#include <ctime>',
      'inline std::tm* localtime_r(const std::time_t* t, std::tm* out) { return localtime_s(out, t) == 0 ? out : nullptr; }') |
        Out-File "$b\posix_shim.h" -Encoding ascii
    @("@call `"$vs\VC\Auxiliary\Build\vcvars64.bat`" >nul",
      "cmake -S `"$src`" -B `"$b`" -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_CXX_COMPILER=cl -DPS2X_IOP_BUILD_TESTS=ON || exit /b 1",
      "cmake --build `"$b`" --parallel 2 --target ps2_iop ps2_iop_emulator_tests ps2_iop_compatibility_tests ps2_iop_import_version_tests ps2_iop_spu2_tests || exit /b 1",
      "cd /d `"$b`"",
      "cl /nologo /std:c++20 /EHsc /MD /O2 /DNDEBUG /FI`"$b\posix_shim.h`" /I`"$src\include`" /I`"$src\src`" `"$src\tests\iop_import_tests.cpp`" ps2_iop.lib /Fo:shim_import.obj /Fe:ps2_iop_import_tests.exe || exit /b 1",
      "ctest --output-on-failure --timeout 60 -j 2") | Out-File "$b\run.cmd" -Encoding ascii
    cmd /c "`"$b\run.cmd`" > `"$logs\iop.log`" 2>&1"
    $code = $LASTEXITCODE
    Select-String -Path "$logs\iop.log" -Pattern 'tests passed|error [CL]|\(Failed\)|\*\*\*|FAILED:|Passed ' | ForEach-Object { $_.Line }
    "codigo=$code"
}
$jobs = $main, $cache, $iop
$null = $jobs | Wait-Job -Timeout 540
foreach ($j in $jobs) {
    "=== $($j.Name): $($j.State)"
    Receive-Job $j -ErrorAction Continue
}
$jobs | Remove-Job -Force
