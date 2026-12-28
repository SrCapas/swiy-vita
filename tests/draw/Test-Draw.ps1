# O clarao da tela de titulo, os textos, a memoria das texturas, a leitura da cadeia, os tamanhos menores das texturas e o giroscopio, sem o jogo: compila src\scar_draw.c e src\scar_gyro.c com um PS2RC de mentira (fake\) e confere.
#   Test-Draw.ps1            (no Linux: gcc -std=gnu11 -Itests/draw/fake -Isrc tests/draw/test_draw.c -lm)
$ErrorActionPreference = 'Stop'
$R = Split-Path (Split-Path $PSScriptRoot -Parent) -Parent
$gcc = "$R\toolchain\w64devkit\bin\gcc.exe"
$out = "$R\out\ps2rc\draw-test"
$env:PATH = "$(Split-Path $gcc);$env:PATH"
New-Item -ItemType Directory -Force $out | Out-Null
$bad = 0
Push-Location $out                                                    # o teste do giroscopio grava um gyro.txt
try {
    foreach ($t in 'test_draw', 'test_room', 'test_gyro', 'test_chain', 'test_sizes') {
        & $gcc -std=gnu11 -O1 -Wall "-I$PSScriptRoot\fake" "-I$R\src" "$PSScriptRoot\$t.c" -lm -o "$out\$t.exe"
        if ($LASTEXITCODE) { $bad++; continue }
        & "$out\$t.exe"
        if ($LASTEXITCODE) { $bad++ }
    }
} finally { Pop-Location }
if ($bad) { throw "$bad teste(s) com erro" }
