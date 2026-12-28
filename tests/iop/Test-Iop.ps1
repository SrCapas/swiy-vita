# Tests of the IOP side: core edits, compile checks (PC and Vita), disc map against the ISO, modules in a harness.
# Needs the output of tools\Convert-Iop.ps1 and tools\ps2rc_disc_map.py. Game data stays under out\.
$ErrorActionPreference = 'Stop'
$R = Split-Path -Parent (Split-Path -Parent $PSScriptRoot)
$C = Join-Path $R 'third_party\ffxii-vita-ref\PS2RC-Vita-custom'
$Iop = Join-Path $R 'out\ps2rc\iop'
$T = Join-Path $Iop 'test'
$iso = @(Get-ChildItem (Join-Path $R 'input\ps2') -Filter *.iso)[0].FullName
$env:PATH = (Join-Path $R 'toolchain\w64devkit\bin') + ';' + $env:PATH
$env:VITASDK = Join-Path $R 'toolchain\vitasdk'
$arm = Join-Path $R 'toolchain\vitasdk\bin\arm-vita-eabi-gcc.exe'
if (Test-Path $T) { Remove-Item $T -Recurse }
New-Item -ItemType Directory -Force "$T\pc", "$T\vita" | Out-Null

& "$R\toolchain\python\python.exe" -B "$PSScriptRoot\apply_core_edits.py" $C "$T\core" "$R\ps2rc-pack\SLUS-21111_v1.00\core-edits\iop.json"
if ($LASTEXITCODE -ne 0) { throw 'core edits do not apply' }
$syms = 'scar_iop_audio', 'scar_iop_core', 'scar_iop_sdrdrv'
# the table mk/build.sh writes from pack.toml's iop_modules
@('#include "hle_iop_rt.h"') + ($syms | ForEach-Object { "extern const IopModule $_;" }) + @(
    'const HleIopModuleEntry hle_iop_modules[] = {'
    '    { "AUDIO.IRX", &scar_iop_audio }, { "CORE.IRX", &scar_iop_core }, { "SDRDRV.IRX", &scar_iop_sdrdrv }, { 0, 0 }'
    '};') | Set-Content "$T\hle_iop_modules.c" -Encoding ascii

$inc = "-I$T\core\hle\core", "-I$C\hle\core", "-I$C\ps2rc\iop\rt", "-I$C\runtime", "-I$R\src"
$def = '-std=gnu11', '-DHLE_HAVE_IOP_RT', '-Wall', '-Wno-parentheses', '-Wno-format', '-Wno-unused-function', '-Wno-unused-variable'
$units = @("$T\core\hle\core\hle_iop_rt.c", "$T\core\hle\core\hle_disc.c", "$C\hle\core\hle_spu2.c", "$C\ps2rc\iop\rt\iop_rt.c",
    "$C\ps2rc\iop\rt\iop_rt_libs.c", "$R\src\scar_iop.c", "$T\hle_iop_modules.c") + ($syms | ForEach-Object { "$Iop\$_.c" })
foreach ($u in $units) {
    $o = [IO.Path]::GetFileNameWithoutExtension($u) + '.o'
    $x = if ($u -like '*scar_iop.c') { '-Wextra', '-Wno-unused-parameter', '-Werror' } else { @() }
    & gcc -O1 -g $def $x "-I$PSScriptRoot" $inc -c $u -o "$T\pc\$o"
    if ($LASTEXITCODE -ne 0) { throw "gcc: $u" }
    & $arm -mcpu=cortex-a9 -mfpu=neon -mthumb -O2 -fno-strict-aliasing -DHLE_VITA $def $x $inc -c $u -o "$T\vita\$o"
    if ($LASTEXITCODE -ne 0) { throw "arm-vita-eabi-gcc: $u" }
}
"compiled $($units.Count) units for the PC and for the Vita"
$objs = Get-ChildItem "$T\pc\*.o" | ForEach-Object FullName
& gcc -O1 -g $def "-I$PSScriptRoot" $inc "$PSScriptRoot\iop_test.c" "$PSScriptRoot\iop_test_plat.c" $objs -o "$T\iop_test.exe"
if ($LASTEXITCODE -ne 0) { throw 'link' }
$fail = 0
foreach ($a in 'disc', 'disc quiet', 'iop') {
    $k = $a -split ' '
    $rest = @($k | Select-Object -Skip 1)
    & "$T\iop_test.exe" $k[0] $iso "$R\out\ps2rc\disc" @rest
    if ($LASTEXITCODE -ne 0) { $fail++; "exit code $LASTEXITCODE" }
}
if ($fail) { throw "$fail test program(s) failed" }
'Test-Iop: all passed'
