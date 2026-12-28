# Test-WinLayer.ps1 - builds and runs the checks of the Windows layer (src\win). Takes seconds.
# Output: out\ps2rc\tests\winlayer
param([string]$Opt = '-O1')
$R = Split-Path (Split-Path $PSScriptRoot)
$bin = "$R\toolchain\w64devkit\bin"
$env:PATH = "$bin;$env:PATH"
$out = "$R\out\ps2rc\tests\winlayer"
New-Item -ItemType Directory -Force $out | Out-Null
Set-Location $out
$src = @("$PSScriptRoot\test_winlayer3.c", "$PSScriptRoot\test_winlayer.c", "$PSScriptRoot\test_winlayer2.c")
$src += Get-ChildItem "$R\src\win\*" -Include *.c, *.S | ForEach-Object { $_.FullName }
if (Test-Path test.exe) { Remove-Item test.exe }
& "$bin\gcc.exe" $Opt -g -std=gnu11 -Wall -D_FILE_OFFSET_BITS=64 -frounding-math -fno-strict-aliasing -mcmodel=small "-I$R\src\win\include" "-I$R\src\win" -o test.exe $src '-Wl,--image-base=0x400000' '-Wl,--disable-dynamicbase'
if ($LASTEXITCODE) { 'FAILED: compile'; exit 1 }
$fail = 0
& .\test.exe
if ($LASTEXITCODE) { $fail++; "FAIL: exit code $LASTEXITCODE" }
foreach ($c in 'segv', 'overflow', 'memcpy', 'call0', 'div', 'ill', 'abort', 'guard') {
    foreach ($where in 'coroutine', 'main') {
        "--- $c ($where)"
        if ($where -eq 'main') { & .\test.exe $c main } else { & .\test.exe $c }
        if ($LASTEXITCODE -ne 6) { $fail++; "FAIL: exit code $LASTEXITCODE (6 expected)" }
    }
}
if ($fail) { "FAILED: $fail"; exit 1 }
'ALL PASSED'
