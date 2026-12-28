# Monta a pasta do teste de velocidade para o Vita (out\vita-velocidade). Contem dados do jogo: so para uso proprio, nunca vai ao GitHub.
# A ISO entra como hardlink da copia em input\ps2: nao ocupa espaco de novo; nao editar nenhuma das duas.
param([int]$Frames = 2700)
$ErrorActionPreference = 'Stop'
$R = Split-Path $PSScriptRoot -Parent; $B = "$R\out\ps2rc\build-vita"; $M = "$R\out\ps2rc\build-vita-medidor"; $D = "$R\out\ps2rc\disc"; $T = "$R\out\vita-velocidade"
$data = "$T\COPIAR PARA ux0 data\ps2rc\SLUS-21111_v1.00"
$iso = @(Get-ChildItem "$R\input\ps2" -Filter *.iso); if ($iso.Count -ne 1) { throw 'preciso de uma unica ISO em input\ps2' }
foreach ($f in "$B\ps2rc.vpk", "$B\build_id.txt", "$M\ps2rc.vpk", "$M\build_id.txt", "$D\discmap.txt", "$D\iso_meta.bin", "$D\disc\SLUS_211.11") { if (-not (Test-Path $f)) { throw "falta $f" } }
New-Item -ItemType Directory -Force "$data\disc\IRX", "$data\memcard" | Out-Null
Copy-Item "$B\ps2rc.vpk" "$T\1-velocidade.vpk" -Force
Copy-Item "$M\ps2rc.vpk" "$T\2-medidor.vpk" -Force
if (Test-Path "$T\scarface-velocidade.vpk") { Remove-Item "$T\scarface-velocidade.vpk" -Confirm:$false }   # nome da primeira rodada
Copy-Item "$D\discmap.txt", "$D\iso_meta.bin" $data -Force
Copy-Item "$D\disc\*" "$data\disc" -Recurse -Force
if (-not (Test-Path "$data\disc\DISC.ISO")) { New-Item -ItemType HardLink -Path "$data\disc\DISC.ISO" -Target $iso[0].FullName | Out-Null }
# o mesmo roteiro do PC: pula a abertura, passa pelo menu e aperta X na mansao
$pad = @('5-5.3:0008', '7-7.3:4000', '9-9.3:0008', '11-11.3:4000', '14-14.3:4000', '16.5-16.8:4000', '19-19.3:1000')
for ($q = 21; $q -lt $Frames / 60; $q += 2) { $pad += "$q-$q.3:4000" }
$u = New-Object Text.UTF8Encoding $false
[IO.File]::WriteAllText("$data\args.txt", "--clock 444 --paced 0 --gfx 0 --fields 2 --speed 5 --max-seconds 1800 --max-frames $Frames --probe-pc 36-44.8 --pad $($pad -join ',')`n", $u)
[IO.File]::WriteAllText("$data\job.txt", "SCARFACE: TESTE DE VELOCIDADE, SEM IMAGEM`n", $u)
$id = [IO.File]::ReadAllText("$B\build_id.txt").Trim() + " e " + [IO.File]::ReadAllText("$M\build_id.txt").Trim()
$texto = @"
SCARFACE NO VITA - TESTE DE VELOCIDADE   (montagens $id)

O que e: o jogo roda sozinho por dentro, SEM IMAGEM, da abertura ate o tiroteio da mansao. A tela mostra so texto.
Sao dois programas: o 1 mede a velocidade; o 2 mostra onde o tempo e gasto (e um pouco mais lento, e normal).

ANTES
- Bateria acima de 50% ou no carregador. Sem overclock: no PSVshell, deixe tudo no padrao.

COPIAR (VitaShell, SELECT = USB)
- SE JA FEZ O TESTE ANTERIOR neste Vita, copie so 3 arquivos; o jogo ja esta la:
    COPIAR PARA ux0 data\ps2rc\SLUS-21111_v1.00\args.txt   para   ux0:data/ps2rc/SLUS-21111_v1.00/   (substituir)
    1-velocidade.vpk  e  2-medidor.vpk                     para   ux0:
- SE E A PRIMEIRA VEZ: copie a pasta "ps2rc" inteira para ux0:data/ (4 GB livres, demora) e os dois .vpk para ux0:
- Instale os dois .vpk pelo VitaShell (X em cima de cada um).

RODAR (uma vez cada, NESTA ORDEM; nao aperte nada durante)
1. Abra "Scarface (PS2RC)". Espere aparecer FINISHED (2 a 15 minutos). Aperte START para sair.
2. Abra "Scarface (PS2RC) MEDIDOR". Espere FINISHED. Aperte START para sair.
   Passou de 30 minutos: ele para sozinho.

TRAZER DE VOLTA, de ux0:data/ps2rc/SLUS-21111_v1.00/
   stacks.txt   e, de ux0:data/scarfacewiy/logs/, os dois arquivos mais novos (velocidade e medidor)
Se um deles fechar sozinho: mande uma foto da tela e o psp2core mais novo de ux0:data/, e nao precisa rodar o outro.

Esta pasta tem dados do seu jogo: nao compartilhe.
"@
[IO.File]::WriteAllText("$T\LEIA-ME.txt", $texto.Replace("`r`n", "`n").Replace("`n", "`r`n"), $u)
Get-ChildItem $T -Recurse -File | ForEach-Object { '{0,12} {1}' -f $_.Length, $_.FullName.Substring($T.Length + 1) }
"pronto: $T ($id)"
