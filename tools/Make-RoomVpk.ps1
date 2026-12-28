# Monta a sala gravada como programa do Vita (vita\room\room.c): out\sala\sala.vpk. Tem dados do jogo: so para o proprio Vita.
#   Make-RoomVpk.ps1 -Dump out\ps2rc\runs\p3d-c       pasta com p3d.bin e p3d_ram.bin (Play-Ps2rc.ps1 -Extra '--p3d-dump N')
param([string]$Dump = '')
$ErrorActionPreference = 'Stop'
$R = Split-Path $PSScriptRoot -Parent; $O = "$R\out\sala"; $K = "$R\toolchain\vitasdk\bin"
if (-not $Dump) { $Dump = "$R\out\ps2rc\runs\p3d-c" }
New-Item -ItemType Directory -Force $O | Out-Null
function Step([string]$what, [string]$exe, [string[]]$a) {
    $old = $ErrorActionPreference; $ErrorActionPreference = 'Continue'
    & $exe @a 2>&1 | ForEach-Object { "$_" }
    $code = $LASTEXITCODE; $ErrorActionPreference = $old
    if ($code) { throw "$what falhou ($code)" }
}
Step 'conversao da sala' "$R\toolchain\python\python.exe" @("$R\tools\make_room.py", "$Dump\p3d.bin", "$O\room.bin")
$id = Get-Date -Format 'MMdd-HHmm'
$env:PATH = "$K;$env:PATH"
Push-Location $O
try {
    Remove-Item sala.elf, sala.velf, eboot.bin, param.sfo, sala.vpk -ErrorAction Ignore -Confirm:$false
    Step 'compilacao' "$K\arm-vita-eabi-gcc.exe" (@('-O2', '-std=gnu11', '-Wall', '-Wextra', '-mcpu=cortex-a9', '-mfpu=neon', '-mthumb', "-DBUILD_ID=\`"$id\`"",
        "$R\vita\room\room.c", '-o', 'sala.elf', '-Wl,-q') + ('-lvitashark -lSceShaccCgExt -ltaihen_stub -lSceShaccCg_stub -lSceGxm_stub -lSceDisplay_stub ' +
        '-lSceCtrl_stub -lScePower_stub -lSceSysmem_stub -lSceIofilemgr_stub -lSceLibKernel_stub -lSceKernelThreadMgr_stub -lSceProcessmgr_stub -lm' -split ' '))
    Step 'vita-elf-create' "$K\vita-elf-create.exe" @('sala.elf', 'sala.velf')
    Step 'vita-make-fself' "$K\vita-make-fself.exe" @('-s', 'sala.velf', 'eboot.bin')
    Step 'vita-mksfoex' "$K\vita-mksfoex.exe" @('-s', 'TITLE_ID=SCRF21113', 'Scarface SALA (teste da GPU)', 'param.sfo')
    Step 'vita-pack-vpk' "$K\vita-pack-vpk.exe" @('-s', 'param.sfo', '-b', 'eboot.bin', '-a', 'room.bin=room.bin', 'sala.vpk')
} finally { Pop-Location }
"pronto: $O\sala.vpk ($([Math]::Round((Get-Item "$O\sala.vpk").Length / 1MB, 2)) MB), montagem $id"
