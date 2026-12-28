# run_tests.ps1 - builds and runs the graphics tests on the PC and compiles the modules for the Vita. Seconds, one job.
# The core is only read: core-edits\graphics.json goes onto a copy in out\gfx-tests.
$ErrorActionPreference = 'Stop'
$R = Split-Path (Split-Path $PSScriptRoot)
$out = "$R\out\gfx-tests"
$core = "$R\third_party\ffxii-vita-ref\PS2RC-Vita-custom"
$env:PATH = "$R\toolchain\w64devkit\bin;$env:PATH"
$vgcc = "$R\toolchain\vitasdk\bin\arm-vita-eabi-gcc.exe"
function Invoke-Step([string]$exe, [string[]]$a) { & $exe @a; if ($LASTEXITCODE) { throw "failed ($LASTEXITCODE): $exe $a" } }
New-Item -ItemType Directory -Force "$out\core\hle", "$out\stub" | Out-Null
Copy-Item "$core\hle\core" "$out\core\hle" -Recurse -Force
Copy-Item "$core\runtime" "$out\core" -Recurse -Force
Set-Content "$out\stub\ucontext.h" 'typedef struct { int x; } ucontext_t;' -Encoding ascii     # hle_plat.h's include; unused here
$json = Get-Content "$R\ps2rc-pack\SLUS-21111_v1.00\core-edits\graphics.json" -Raw -Encoding utf8
foreach ($e in ($json | ConvertFrom-Json)) {
    $f = "$out\core\" + $e.file.Replace('/', '\')
    $t = [IO.File]::ReadAllText($f)
    $i = $t.IndexOf($e.old, [StringComparison]::Ordinal)
    if ($i -lt 0 -or $t.IndexOf($e.old, $i + 1, [StringComparison]::Ordinal) -ge 0) { throw "core edit does not apply exactly once: $($e.old)" }
    [IO.File]::WriteAllText($f, $t.Substring(0, $i) + $e.new + $t.Substring($i + $e.old.Length))
}
$src = 'gs', 'gif', 'vif', 'vu' | ForEach-Object { "$R\src\scar_$_.c" }
$inc = "-I$out\stub", "-I$out\core\hle\core", "-I$out\core\runtime"
$mmio = "$out\core\hle\core\hle_mmio.c"
Invoke-Step gcc (@('-O2', '-Wall', '-std=gnu11', "$PSScriptRoot\test_gfx.c") + $src + @('-o', "$out\test_gfx.exe"))
Invoke-Step gcc (@('-O2', '-Wall', '-Wno-parentheses', '-std=gnu11') + $inc + @("$PSScriptRoot\test_core_dma.c", "$PSScriptRoot\pack_glue_example.c", $mmio) + $src + @('-o', "$out\test_core_dma.exe"))
foreach ($s in ($src + @("$PSScriptRoot\pack_glue_example.c", $mmio))) {
    Invoke-Step $vgcc (@('-c', '-O2', '-Wall', '-Wno-parentheses', '-std=gnu11') + $inc + @($s, '-o', "$out\vita.o"))
}
Write-Output 'Vita compiler: all sources compiled'
Invoke-Step "$out\test_gfx.exe" @($out)
Invoke-Step "$out\test_core_dma.exe" @()
