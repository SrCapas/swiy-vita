<#
.SYNOPSIS
  Do disco da propria pessoa ate o VPK: baixa as ferramentas, converte o jogo e monta tudo neste PC. Um comando so; se parar, rode de novo que ele continua.
.DESCRIPTION
  Precisa: Windows 10 ou 11 de 64 bits, uns 20 GB livres, internet na primeira vez, e a imagem (.iso) do SEU disco de Scarface: The World Is Yours,
  PS2, versao americana (SLUS-21111, 1.00). Nada do jogo sai deste PC. Nao passe adiante o que sair em out\: cada pessoa monta do seu disco.
.PARAMETER Iso
  A imagem do disco. Fica onde esta; so precisa ser indicada na primeira vez.
.PARAMETER Jobs
  Processos ao mesmo tempo (padrao: um a menos que os do PC, ate 10; um para cada 1,5 GB de memoria).
.PARAMETER SoFerramentas
  Baixa e confere as ferramentas e para.
#>
param([string]$Iso = '', [int]$Jobs = 0, [switch]$SoFerramentas)
$ErrorActionPreference = 'Stop'
[Net.ServicePointManager]::SecurityProtocol = 'Tls12'; $ProgressPreference = 'SilentlyContinue'
$R = Split-Path $PSScriptRoot -Parent; $T = "$R\toolchain"; $Down = "$T\downloads"; $W = "$R\out\ps2rc"; $P = "$R\ps2rc-pack\SLUS-21111_v1.00"
$Core = "$R\third_party\ffxii-vita-ref\PS2RC-Vita-custom"; $py = "$T\python\python.exe"; $u = New-Object Text.UTF8Encoding $false
$tar = "$env:SystemRoot\System32\tar.exe"
$t0 = Get-Date
function Say([string]$s) { '[{0,5:n1} min] {1}' -f ((Get-Date) - $t0).TotalMinutes, $s }
function Run([string]$what, [string]$exe, [string[]]$with) { & $exe @with | Out-Host; if ($LASTEXITCODE) { throw "$what falhou (codigo $LASTEXITCODE)" } }
if ($R -match '[^\x20-\x7E]' -or $R.Length -gt 60) { throw "ponha a pasta num caminho curto e sem acentos, por exemplo C:\swiy-vita (agora: $R)" }
if (-not (Test-Path $tar)) { throw 'falta o tar do Windows (10 de 2018 em diante)' }
if ($Jobs -lt 1) {
    $mem = (Get-CimInstance Win32_ComputerSystem).TotalPhysicalMemory / 1GB
    $Jobs = [Math]::Max(1, [Math]::Min(10, [Math]::Min([Environment]::ProcessorCount - 1, [int]($mem / 1.5))))
}

# ---- 1. ferramentas: nome, endereco oficial, SHA-256
$sdk = 'https://github.com/vitasdk/packages/releases/download/master'
$list = @(
    @('python-3.12.10-embed-amd64.zip', 'https://www.python.org/ftp/python/3.12.10/python-3.12.10-embed-amd64.zip', '4acbed6dd1c744b0376e3b1cf57ce906f9dc9e95e68824584c8099a63025a3c3'),
    @('pyelftools-0.33-py3-none-any.whl', 'https://files.pythonhosted.org/packages/py3/p/pyelftools/pyelftools-0.33-py3-none-any.whl', 'f215ad5f47d3f1373a21496a6c9e0707c622840d0622f23ff7ce08678b020036'),
    @('w64devkit-x64-2.12.1.7z.exe', 'https://github.com/skeeto/w64devkit/releases/download/v2.12.1/w64devkit-x64-2.12.1.7z.exe', '4b83a2d99084cd47a63d7845cfcf6cb21423a2b941ef59f7b17d152d82e3333a'),
    @('vitasdk-x86_64-w64-mingw32-2026-12-20_22-17-17.tar.bz2', 'https://github.com/vitasdk/autobuilds/releases/download/sdk-snapshot-20261220.1024.1/vitasdk-x86_64-w64-mingw32-2026-12-20_22-17-17.tar.bz2', '7330391a582ee4b03e3c3c36c5d517fd98dedf1be40b3553951d1db0471fc826'),
    @('zlib.tar.xz', "$sdk/zlib.tar.xz", 'f39cea16c176f93dc744597113f093db0d48adf23dd25a14ee0d2ec47df17fa6'),
    @('vitaShaRK.tar.xz', "$sdk/vitaShaRK.tar.xz", '704af0538cf0bd8b55af33b69e807e903589244460a6797fb85c7ac8553dfd30'),
    @('SceShaccCgExt.tar.xz', "$sdk/SceShaccCgExt.tar.xz", 'ded53f55e59a39b32cc1167d8a00f46b239e9844eb8a65870d3dba2f30fa88ba'),
    @('taihen.tar.xz', "$sdk/taihen.tar.xz", 'afced213d9d308a665ef91809fd728614a92ec31b2fcf61cf1f6a3e98bec4014'))
New-Item -ItemType Directory -Force $Down, $W, "$R\input\ps2" | Out-Null
function Get-One([string]$name, [string]$url, [string]$sum) {
    $f = "$Down\$name"
    if (-not (Test-Path $f)) {
        Say "baixando $name" | Out-Host
        Invoke-WebRequest $url -OutFile "$f.parte" -UseBasicParsing
        Move-Item "$f.parte" $f
    }
    if ($sum -and (Get-FileHash $f).Hash -ne $sum) {
        Remove-Item $f -Confirm:$false
        throw "$name nao e o arquivo esperado (o endereco pode ter um mais novo). Apaguei o que baixou; rode de novo e, se repetir, avise no repositorio"
    }
    $f
}
$file = @{}; foreach ($q in $list) { $file[$q[0]] = Get-One $q[0] $q[1] $q[2] }
if (-not (Test-Path $py)) { Expand-Archive $file['python-3.12.10-embed-amd64.zip'] "$T\python" -Force }
if (-not (Test-Path "$T\python\Lib\site-packages\elftools")) {
    New-Item -ItemType Directory -Force "$T\python\Lib\site-packages" | Out-Null
    Run 'pyelftools' $tar @('-xf', $file['pyelftools-0.33-py3-none-any.whl'], '-C', "$T\python\Lib\site-packages")
    [IO.File]::WriteAllText("$T\python\python312._pth", "python312.zip`n.`nLib\site-packages`n", $u)
}
if (-not (Test-Path "$T\w64devkit\bin\gcc.exe")) { Say 'abrindo o w64devkit'; Run 'w64devkit' $file['w64devkit-x64-2.12.1.7z.exe'] @('-y', "-o$T") }
# o tar de alguns Windows 10 nao abre .bz2 nem .xz: o Python daqui descompacta e o tar so extrai
function Expand-Tar([string]$what, [string]$from, [string]$to) {
    Run $what $py @('-c', 'import sys,bz2,lzma,shutil; shutil.copyfileobj((bz2 if sys.argv[1].endswith("bz2") else lzma).open(sys.argv[1]),open(sys.argv[2],"wb"),1<<20)'.Replace('"', '\"'), $from, "$Down\aberto.tar")
    Run $what $tar @('-xf', "$Down\aberto.tar", '-C', $to)
    Remove-Item "$Down\aberto.tar" -Confirm:$false
}
if (-not (Test-Path "$T\vitasdk\.pronto")) {
    Say 'abrindo o vitasdk (alguns minutos)'
    Expand-Tar 'vitasdk' $file['vitasdk-x86_64-w64-mingw32-2026-12-20_22-17-17.tar.bz2'] $T
    foreach ($q in 'zlib', 'vitaShaRK', 'SceShaccCgExt', 'taihen') { Expand-Tar $q $file["$q.tar.xz"] "$T\vitasdk\arm-vita-eabi" }
    [IO.File]::WriteAllText("$T\vitasdk\.pronto", 'ok', $u)
}
# o PS2RC (SandstoneDev), na arvore para o Vita (Handsome-B), exatamente na versao usada aqui
$rev = 'efddd4f84f60dc56a094fc78ac060d6f2868444f'
if (-not (Test-Path "$Core\ps2rc\pipeline\translate.py")) {
    $z = Get-One "PS2RC-Vita-custom-$rev.zip" "https://github.com/Handsome-B/PS2RC-Vita-custom/archive/$rev.zip" ''
    New-Item -ItemType Directory -Force (Split-Path $Core) | Out-Null
    Expand-Archive $z "$Down\nucleo" -Force
    Move-Item "$Down\nucleo\PS2RC-Vita-custom-$rev" $Core
}
foreach ($f in $py, "$T\w64devkit\bin\gcc.exe", "$T\vitasdk\bin\arm-vita-eabi-gcc.exe", "$T\vitasdk\arm-vita-eabi\include\zlib.h", "$Core\LICENSE") { if (-not (Test-Path $f)) { throw "falta $f" } }
Say 'ferramentas prontas'
if ($SoFerramentas) { return }

# ---- 2. o disco da pessoa
$has = @(Get-ChildItem "$R\input\ps2" -Filter *.iso)
if (-not $has.Count) {
    if (-not $Iso) { throw 'diga onde esta a imagem do seu disco: -Iso "C:\pasta\jogo.iso"' }
    $Iso = (Resolve-Path $Iso).Path
    try { New-Item -ItemType HardLink -Path "$R\input\ps2\scarface.iso" -Target $Iso | Out-Null } catch { Say 'copiando a imagem'; Copy-Item $Iso "$R\input\ps2\scarface.iso" }
    $has = @(Get-ChildItem "$R\input\ps2" -Filter *.iso)
}
if ($has.Count -ne 1) { throw 'deixe uma unica .iso em input\ps2' }
$Iso = $has[0].FullName; $D = "$W\disc"; $C = "$W\conv"
if (-not (Test-Path "$D\iso_meta.bin") -or -not (Test-Path "$D\disc\SLUS_211.11")) { Say 'lendo o disco'; Run 'a leitura do disco' $py @("$PSScriptRoot\ps2rc_disc_map.py", '--core', $Core, '--iso', $Iso, '--out', $D) }
$want = [regex]::Match([IO.File]::ReadAllText("$P\pack.toml"), 'elf_sha256 = "(\w+)"').Groups[1].Value
if ((Get-FileHash "$D\disc\SLUS_211.11").Hash -ne $want) { throw 'este disco e de outra versao: so serve a americana 1.00 (SLUS-21111)' }
New-Item -ItemType Directory -Force "$C\overlays" | Out-Null
Copy-Item "$D\disc\SLUS_211.11", "$D\disc\SYSTEM.CNF" $C -Force
if (@(Get-ChildItem "$C\overlays" -Filter 'ov*.bin').Count -ne 6) {
    Run 'os blocos extras' $py @("$PSScriptRoot\ps2rc_extract_overlays.py", $Core, "$C\SLUS_211.11", $Iso, "$W\overlays")
    6..11 | ForEach-Object { Copy-Item "$W\overlays\ov$_.bin" "$C\overlays" }
}

# ---- 3. conversao
if (-not (Test-Path "$W\iop\scar_iop_sdrdrv.c")) { Say 'convertendo os modulos de som'; & "$PSScriptRoot\Convert-Iop.ps1" -Iso $Iso | Out-Host }
$ver = -join ('ps2rc_translate.py', 'ps2rc_functions.py' | ForEach-Object { (Get-FileHash "$PSScriptRoot\$_").Hash.Substring(0, 8) })
if (-not (Test-Path "$W\trans_uhxm\.pronto") -or [IO.File]::ReadAllText("$W\trans_uhxm\.pronto") -ne $ver) {
    Say 'convertendo o jogo (10 a 40 minutos)'
    Run 'a lista de inicio' $py @("$PSScriptRoot\ps2rc_translate.py", '--core', $Core, '--elf', "$C\SLUS_211.11", '--seeds', '--out', "$W\extra_seeds.json")
    Run 'a busca de funcoes' $py @("$PSScriptRoot\ps2rc_functions.py", $Core, $C, $W, '--seeds', "$W\extra_seeds.json")
    $env:PS2RC_CORE = $Core; $env:PS2RC_WORK = $W; $env:PS2RC_DISC = $C; $env:PS2RC_TRANSLATE_JOBS = [Math]::Min($Jobs, 6)
    Run 'a conversao' $py @("$PSScriptRoot\ps2rc_translate.py", '--pack', $P)
    if (-not (Test-Path "$W\trans_uhxm")) { throw 'a conversao nao deixou out\ps2rc\trans_uhxm' }
    Run 'a conferencia da conversao' $py @("$PSScriptRoot\check_exact_calls.py", $W)
    [IO.File]::WriteAllText("$W\trans_uhxm\.pronto", $ver, $u)
}
# os programas da VU0 so aparecem com o jogo andando: uma partida curta no PC, sem imagem
if (-not (Test-Path "$W\vu0\.pronto")) {
    New-Item -ItemType Directory -Force "$W\vu0\dump" | Out-Null
    Run 'a tabela da VU0' $py @("$PSScriptRoot\convert_vu0.py", $R)
    Say 'montando a versao de PC (para a partida curta)'
    & "$PSScriptRoot\Build-Ps2rc.ps1" -Target pc -Jobs $Jobs | Select-Object -Last 1 | Out-Host
    Say 'partida curta'
    $pad = '14-14.3:4000,16.5-16.8:4000,19-19.3:1000,21-21.3:4000,23-23.3:4000'
    try { & "$PSScriptRoot\Play-Ps2rc.ps1" -Name montar -Pad $pad -From 99999 -Every 99999 -Seconds 120 -Extra "--gfx 0 --native 1 --fields 2 --max-frames 5000 --vu0-dump `"$("$W\vu0\dump".Replace('\', '/'))`"" *>&1 | Out-Null } catch { }
    if (-not @(Get-ChildItem "$W\vu0\dump" -Filter *.bin).Count) { throw 'a partida curta nao chegou ao jogo: veja out\ps2rc\runs\montar\run.log' }
    Run 'os programas da VU0' $py @("$PSScriptRoot\convert_vu0.py", $R)
    [IO.File]::WriteAllText("$W\vu0\.pronto", 'ok', $u)
}

# ---- 4. o Vita
Say 'montando para o Vita (15 a 60 minutos)'
& "$PSScriptRoot\Build-Ps2rc.ps1" -Target vita -Lto -Beside -Jobs $Jobs -BuildDir "$W\build-vita-lto" | Select-Object -Last 1 | Out-Host
if (-not (Test-Path "$W\build-vita-lto\eboot.bin")) { throw 'a montagem do Vita falhou: veja out\ps2rc\build-vita-lto\compile.log' }
& "$PSScriptRoot\Make-VitaImage.ps1" -Pasta vita-pronto -SoJogo | Out-Host
$V = "$R\out\vita-pronto\COPIAR PARA ux0 data\scarfacewiy"
New-Item -ItemType Directory -Force "$V\disc", "$V\memcard" | Out-Null
Copy-Item "$D\discmap.txt", "$D\iso_meta.bin" $V -Force
Copy-Item "$D\disc\*" "$V\disc" -Recurse -Force
if (-not (Test-Path "$V\disc\DISC.ISO")) { New-Item -ItemType HardLink -Path "$V\disc\DISC.ISO" -Target $Iso | Out-Null }
Say "PRONTO: $R\out\vita-pronto (leia o LEIA-ME.txt)"