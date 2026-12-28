# Extracts the game's IRX modules from the player's ISO and translates the game's own three (AUDIO, CORE, SDRDRV) to C
# with ps2rc.iop, each linked at its own address. Any problem stops the script with an error.
#   .\Convert-Iop.ps1 [-Iso FILE] [-Compile]     -Compile: also compiles the result with the PC gcc and the Vita compiler
param([string]$Iso, [switch]$Compile)
$ErrorActionPreference = 'Stop'
$R = Split-Path -Parent $PSScriptRoot
$Core = Join-Path $R 'third_party\ffxii-vita-ref\PS2RC-Vita-custom'
$Py = Join-Path $R 'toolchain\python\python.exe'
$Out = Join-Path $R 'out\ps2rc\iop'
if (-not $Iso) {
    $found = @(Get-ChildItem (Join-Path $R 'input\ps2') -Filter *.iso)
    if ($found.Count -ne 1) { throw "expected one .iso in input\ps2, found $($found.Count): use -Iso" }
    $Iso = $found[0].FullName
}
# Load addresses: consecutive from the bottom of the IOP heap (0x1000), 256-byte aligned. src\scar_iop.c reserves these
# ranges at boot, before the game can allocate, so its buffers never land on a module. Md5 = the file this port knows.
$Modules = @(
    @{ File = 'AUDIO.IRX';  Sym = 'scar_iop_audio';  Base = 0x1000; Md5 = '12a8ff3878edcddc1bef92dfa23142fe' }
    @{ File = 'CORE.IRX';   Sym = 'scar_iop_core';   Base = 0x7000; Md5 = 'e116a1448a69ee3e9b55d1fb9f910023' }
    @{ File = 'SDRDRV.IRX'; Sym = 'scar_iop_sdrdrv'; Base = 0xD200; Md5 = 'cdf9e8f76498566abd891f1f786acbf2' }
)
$Irx = Join-Path $Out 'irx'
New-Item -ItemType Directory -Force $Irx | Out-Null

function Invoke-Core([string[]]$Code, [string[]]$Arguments) {
    # the embedded Python ignores PYTHONPATH: a small launcher puts the core on sys.path (and leaves no .pyc in it)
    $tmp = Join-Path $Out '_run.py'
    @('import sys, os', 'sys.dont_write_bytecode = True', "sys.path.insert(0, r'$Core')") + $Code | Set-Content $tmp -Encoding ascii
    try {
        & $Py -B $tmp @Arguments
        if ($LASTEXITCODE -ne 0) { throw "python step failed (exit $LASTEXITCODE): $Arguments" }
    } finally { Remove-Item $tmp }
}

Invoke-Core @(
    'from ps2rc.convert.iso9660 import IsoImage'
    'with IsoImage(sys.argv[1]) as iso:'
    '    es = [e for e in iso.files() if e.path.upper().startswith("IRX/") and e.path.upper().endswith(".IRX")]'
    '    for e in es: iso.copy_to(e, os.path.join(sys.argv[2], e.path.split("/")[-1].upper()))'
    'print("extracted %d IRX files" % len(es))'
    'sys.exit(0 if es else 1)'
) @($Iso, $Irx)

$end = 0x1000
foreach ($m in $Modules) {
    $file = Join-Path $Irx $m.File
    if (-not (Test-Path $file)) { throw "$($m.File) is not on the disc" }
    $md5 = (Get-FileHash $file -Algorithm MD5).Hash.ToLower()
    if ($md5 -ne $m.Md5) { throw "$($m.File): md5 $md5, expected $($m.Md5) (another version of the game?)" }
    $c = Join-Path $Out "$($m.Sym).c"
    if (Test-Path $c) { Remove-Item $c }
    Invoke-Core @('from ps2rc.iop.__main__ import main', 'sys.exit(main(sys.argv[1:]))') `
        @('gen', $file, '--base', ('0x{0:x}' -f $m.Base), '-o', $c, '--sym', $m.Sym)
    if (-not (Test-Path $c)) { throw "$c was not written" }
    $text = [IO.File]::ReadAllText($c)
    if ($text -notmatch $m.Md5) { throw "$c does not carry the module's md5" }
    # descriptor: { name, version, md5, base, image_size, file_size, entry, gp, ...
    if ($text -notmatch "const IopModule\s+$($m.Sym)\s*=\s*\{\s*""[^""]*"",\s*\w+,\s*""[0-9a-f]{32}"",\s*(0x[0-9a-fA-F]+)u?,\s*(0x[0-9a-fA-F]+)u?,") {
        throw "${c}: no descriptor $($m.Sym) in the expected form"
    }
    $base = [Convert]::ToInt32($Matches[1], 16); $size = [Convert]::ToInt32($Matches[2], 16)
    if ($base -ne $m.Base) { throw ("{0} was generated for 0x{1:x}, not 0x{2:x}" -f $m.File, $base, $m.Base) }
    if ($base -lt $end) { throw ("{0} at 0x{1:x} overlaps the module before it (ends at 0x{2:x})" -f $m.File, $base, $end) }
    $end = $base + $size
    '{0,-11} 0x{1:x5}-0x{2:x5}  {3}' -f $m.File, $base, $end, $c
}

if ($Compile) {
    $env:VITASDK = Join-Path $R 'toolchain\vitasdk'
    $env:PATH = (Join-Path $R 'toolchain\w64devkit\bin') + ';' + $env:PATH
    $rt = Join-Path $Core 'ps2rc\iop\rt'
    $arm = Join-Path $R 'toolchain\vitasdk\bin\arm-vita-eabi-gcc.exe'
    $obj = Join-Path $Out 'obj'
    New-Item -ItemType Directory -Force $obj | Out-Null
    foreach ($m in $Modules) {
        $c = Join-Path $Out "$($m.Sym).c"
        & gcc -std=gnu11 -O2 -Wall -Wno-unused -I $rt -c $c -o (Join-Path $obj "$($m.Sym).pc.o")
        if ($LASTEXITCODE -ne 0) { throw "gcc failed on $c" }
        & $arm -mcpu=cortex-a9 -mfpu=neon -mthumb -std=gnu11 -O2 -fno-strict-aliasing -DHLE_VITA -Wall -Wno-unused `
            -I $rt -c $c -o (Join-Path $obj "$($m.Sym).vita.o")
        if ($LASTEXITCODE -ne 0) { throw "arm-vita-eabi-gcc failed on $c" }
        "compiled $($m.Sym) (PC and Vita)"
    }
}
'Convert-Iop: done'
