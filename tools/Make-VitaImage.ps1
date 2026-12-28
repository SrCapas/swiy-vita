# Monta a pasta do teste com imagem (out\vita-imagem): o jogo e o medidor, com o desenho pela GPU do Vita. Para uso proprio, nunca vai ao GitHub.
# Supoe que os dados do jogo ja estao no Vita (tools\Make-VitaTest.ps1). Montar antes build-vita-lto (-Lto), build-vita e, com -Tags,
# build-vita-medidor. O jogo sai em duas montagens: a rapida (-Lto) e a comum, de reserva, para comparar se a rapida falhar.
param([string]$Pasta = 'vita-imagem', [switch]$SoJogo)                    # outra pasta em out\ quando a pessoa ainda esta usando a de sempre
$ErrorActionPreference = 'Stop'
$R = Split-Path $PSScriptRoot -Parent; $T = "$R\out\$Pasta"; $u = New-Object Text.UTF8Encoding $false
$K = "$R\toolchain\vitasdk\bin"; $env:PATH = "$K;$env:PATH"
New-Item -ItemType Directory -Force $T | Out-Null
Get-ChildItem $T -Filter *.vpk | Where-Object { $_.Name -ne 'scarface-memoria.vpk' } | Remove-Item -Confirm:$false
# o roteiro leva ate o tiroteio. No jogo, os controles do Vita valem depois dele; o medidor segue sozinho ate o fim
$pad = @('5-5.3:0008', '7-7.3:4000', '9-9.3:0008', '11-11.3:4000', '14-14.3:4000', '16.5-16.8:4000', '19-19.3:1000')
for ($q = 21; $q -lt 35; $q += 2) { $pad += "$q-$q.3:4000" }
$jogo = $pad -join ','
for ($q = 35; $q -lt 45; $q += 2) { $pad += "$q-$q.3:4000" }
$igual = '--clock 444 --gfx 0 --native 1 --aspect 16:9 --fields 2 --speed 5 --snd 1 --subtitles 1 --cd-async 0'      # disco em paralelo: muda o tempo das cargas e o roteiro dos menus se perde
# a capa vai em todo VPK: a do projeto (capa\) ou a que a pessoa pos em custom\, com o nome dela se houver (custom\README.md); sem ela a montagem para
$C = "$R\out\capa"; $capa = @()
& "$R\toolchain\python\python.exe" "$PSScriptRoot\custom_art.py" $C | Out-Host; if ($LASTEXITCODE) { throw 'custom: veja a linha acima' }
$meu = [IO.File]::ReadAllText("$C\name.txt")
foreach ($q in 'icon0.png', 'pic0.png', 'livearea/contents/bg.png', 'livearea/contents/startup.png', 'livearea/contents/template.xml') {
    if (-not (Test-Path "$C\$q")) { throw "falta capa\$q" }
    $capa += '-a', "$C\$q=sce_sys/$q"
}
# titulos proprios, com as opcoes dentro do VPK (app0:args.txt)
function Pack([string]$vpk, [string]$dir, [string]$title, [string]$name, [string]$opts) {
    if ($meu -and $title -eq 'SCRF21110') { $name = $meu }          # so no VPK oficial; os de teste ficam com os nomes deles
    Push-Location $T
    try {
        [IO.File]::WriteAllText("$T\args.txt", "$opts`n", $u)
        & "$K\vita-mksfoex.exe" -s "TITLE_ID=$title" -s "APP_VER=01.00" $name param.sfo; if ($LASTEXITCODE) { throw 'param.sfo' }
        & "$K\vita-pack-vpk.exe" -s param.sfo -b "$dir\eboot.bin" -a args.txt=args.txt @capa $vpk; if ($LASTEXITCODE) { throw $vpk }
    } finally { Remove-Item param.sfo, args.txt -ErrorAction Ignore -Confirm:$false; Pop-Location }
    [IO.File]::ReadAllText("$dir\build_id.txt").Trim()
}
# a versao oficial: abre como o disco, sem botoes automaticos e sem limite de tempo (2000000000 s = nunca). As outras sao de teste
$oficial = Pack 'scarface.vpk' "$R\out\ps2rc\build-vita-lto" 'SCRF21110' 'SWIY Vita' "$igual --paced 1 --max-seconds 2000000000 --input live --overlay -1 --native-gloss 0 --native-wide 1 --native-layer 1 --gpu-half 1 --cd-async 2 --native-rage 1 --native-sea 1 --native-sharp 8 --gpu-cuts 7 --beside 2 --beside-halves 1 --beside-seen 1 --sndsimd 3"
if ($SoJogo) {
    $texto = @"
SWIY VITA   (montagem $oficial, feita do seu proprio disco)

PRECISA NO VITA: HENkaku/Enso, VitaShell, libshacccg.suprx (o ShaRKBR33D instala) e 4 GB livres em ux0.

1. VitaShell, SELECT = USB. Copie a pasta "scarfacewiy" (dentro de "COPIAR PARA ux0 data") para ux0:data/ (demora, tem 4 GB).
2. Copie scarface.vpk para ux0: e instale (X em cima dele).
3. Abra. Comeca como no PS2: videos (START ou X pula), tela de titulo, e dai em diante e com voce. Sem overclock no PSVshell.

BOTOES QUE O VITA NAO TEM: toque nas bordas da tela. Esquerda: em cima L2, embaixo L3. Direita: em cima R2, embaixo R3. Os avisos do jogo ja mostram isso.
GIROSCOPIO (desligado de fabrica): L + R + direcional para cima liga, e o mesmo de novo desliga. Com ele ligado, L + R + direita deixa mais sensivel
e L + R + esquerda menos: 5 niveis, comeca no 3, mostrados no alto da tela. Ele lembra as escolhas.

DEFEITO NA IMAGEM? L + R + SELECT com ele na tela grava shot-* em ux0:data/scarfacewiy/logs/. Os .log dessa pasta ajudam quem desenvolve.
Os shot-* e fatal-* tem pedacos do jogo: nao publique.

Isto tem dados do SEU jogo: nao passe adiante. Quem quiser, monta do proprio disco.
"@
    [IO.File]::WriteAllText("$T\LEIA-ME.txt", $texto.Replace("`r`n", "`n").Replace("`n", "`r`n"), $u)
    "pronto: $T ($oficial)"
    return
}
$a = Pack 'scarface-imagem.vpk' "$R\out\ps2rc\build-vita-lto" 'SCRF21114' 'Scarface COM IMAGEM' "$igual --paced 1 --max-seconds 1800 --input mix --pad $jogo"
$c = Pack 'scarface-reserva.vpk' "$R\out\ps2rc\build-vita" 'SCRF21116' 'Scarface RESERVA' "$igual --paced 1 --max-seconds 1800 --input mix --pad $jogo"
$b = Pack 'scarface-medidor.vpk' "$R\out\ps2rc\build-vita-medidor" 'SCRF21115' 'Scarface MEDIDOR' "$igual --paced 0 --max-seconds 1800 --max-frames 2700 --probe-pc 36-44.8 --pad $($pad -join ',')"
$null = Pack 'scarface-medidor-livre.vpk' "$R\out\ps2rc\build-vita-medidor" 'SCRF21118' 'Scarface MEDIDOR LIVRE' "$igual --paced 0 --max-seconds 1800 --input mix --pad $jogo"
if (Test-Path "$R\out\ps2rc\build-vita-grava\eboot.bin") { $null = Pack 'scarface-grava-perfil.vpk' "$R\out\ps2rc\build-vita-grava" 'SCRF21119' 'Scarface GRAVA PERFIL' "$igual --paced 1 --max-seconds 1800 --input mix --pad $jogo" }      # Build-Ps2rc.ps1 -PgoRecord
# compara uma opcao com ela mesma desligada, no mesmo lugar do jogo (src\scar_ab.c): sem --paced, para o ganho aparecer
$null = Pack 'scarface-compara.vpk' "$R\out\ps2rc\build-vita-lto" 'SCRF21120' 'Scarface COMPARA' "$igual --paced 0 --max-seconds 1800 --input mix --pad $jogo --iopc1 1 --ab iop --ab-seconds 5"
# o jogo segue o relogio de verdade: quadro atrasado nao vira camera lenta (--rtclock do PS2RC; liga tambem --iopc1)
$null = Pack 'scarface-tempo-real.vpk' "$R\out\ps2rc\build-vita-lto" 'SCRF21121' 'Scarface TEMPO REAL' "$igual --paced 1 --rtclock 1 --max-seconds 1800 --input mix --pad $jogo"
$texto = @"
SCARFACE NO VITA - COM IMAGEM   (montagens $a, $c e $b)

Cenario, personagens, menus e letras desenhados pela GPU do Vita. Com som. Ainda faltam: agua e sombras.

INSTALAR (o jogo ja esta no Vita): copie os .vpk para ux0: e instale pelo VitaShell. Sem overclock no PSVshell.

0. "SWIY Vita" (scarface.vpk) e a VERSAO OFICIAL, candidata a 1.0: teste esta primeiro. Abre como no PS2, com os videos, e nada
   aperta botao sozinho. Sem numeros na tela; o log continua em ux0:data/scarfacewiy/logs.
   Na primeira vez ela muda o nome da pasta ux0:data/ps2rc/SLUS-21111_v1.00 para ux0:data/scarfacewiy (nao precisa copiar os 4 GB de novo).
   As versoes de teste antigas param de achar os dados: use so as desta pasta.
   L2/L3: toque na borda esquerda, em cima/embaixo. R2/R3: borda direita. Giroscopio: L + R + direcional para cima liga e desliga; L + R + direita/esquerda, mais/menos sensivel.

AS OUTRAS SAO SO PARA MEDIR:
1. "Scarface COM IMAGEM": passa pelos menus sozinho (1 a 2 minutos); uns 10 segundos depois da mansao aparecer, os controles sao seus.
   Parado, Tony morre: X recomeca. START e a pausa; triangulo volta. Para sair: botao PS.
   "Scarface RESERVA" e o mesmo jogo, montado do jeito antigo: so use se o COM IMAGEM nao abrir ou travar logo.
2. "Scarface MEDIDOR": nao aperte nada. Roda sozinho ate o tiroteio e para em FINISHED (2 a 3 minutos). E mais lento que o jogo: e normal.

3. "Scarface MEDIDOR LIVRE": voce joga. No patio, com os carros na tela, aperte L + R + START juntos e continue jogando 10 segundos: ele
   grava um stacks-*.txt do trecho. Pode repetir. E mais lento que o jogo: e normal.

4. "Scarface GRAVA PERFIL": voce joga uns 10 minutos, o maximo possivel na cidade (andando, de carro, atirando). Ele anota, uma vez por minuto,
   que caminhos do programa rodam mais, em ux0:data/scarfacewiy/logs/pgo-a.bin e pgo-b.bin. Com esses dois arquivos a proxima montagem sai mais
   rapida no SEU Vita. Este e mais lento que o jogo: e normal. Espere pelo menos 1 minuto depois do ultimo trecho antes de fechar.

5. "Scarface COMPARA": ande pela cidade uns 10 minutos, sem abrir menus. Ele liga e desliga sozinho uma melhoria a cada 5 segundos e anota
   a diferenca no .log (linhas "AB"). Nao precisa olhar nada. Se travar ou o som falhar, isso tambem e resposta: traga o log.

6. "Scarface TEMPO REAL": mesma cidade, dirija e atire uns 5 minutos. Os quadros por segundo NAO sobem; o que muda e a camera lenta, que deve
   sumir. Diga se o jogo ficou melhor ou se algo saiu errado (batidas, missoes, falas fora de hora).

FOTO TECNICA: viu um defeito na imagem? Aperte L + R + SELECT juntos com ele na tela. O jogo para uns segundos e grava tres arquivos shot-*
em ux0:data/scarfacewiy/logs/ (uns 40 MB por foto). Com eles a cena e refeita no PC.

TRAZER, de ux0:data/scarfacewiy/logs/:   os dois arquivos .log mais novos   e o stacks-*.txt      Uma foto da tela ajuda.
Os arquivos shot-*, se tirou, e pgo-a.bin e pgo-b.bin. Se fechar sozinho: fatal-*-memory.bin e o psp2core mais novo de ux0:data/.

Esta pasta tem dados do seu jogo: nao compartilhe.
"@
[IO.File]::WriteAllText("$T\LEIA-ME.txt", $texto.Replace("`r`n", "`n").Replace("`n", "`r`n"), $u)
"pronto: $T ($a, $c e $b)"