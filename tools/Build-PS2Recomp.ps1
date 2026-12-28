<#
.SYNOPSIS
  Configura e compila o PS2Recomp no Windows com o MSVC e as ferramentas portateis do projeto.
.PARAMETER Jobs
  Processos em paralelo. Padrao 2, para caber em 8 GB de RAM.
.PARAMETER Arch
  Conjunto de instrucoes do MSVC. Padrao AVX, porque processadores mais antigos nao tem AVX2.
#>
[CmdletBinding()]
param([int]$Jobs = 2, [string]$Config = 'Release', [ValidateSet('AVX', 'AVX2')][string]$Arch = 'AVX')
$ErrorActionPreference = 'Stop'

$root = Split-Path $PSScriptRoot -Parent
$src = Join-Path $root 'third_party\PS2Recomp'
$build = Join-Path $root 'build\ps2recomp-win'
$tc = Join-Path $root 'toolchain'

# Ambiente do MSVC (x64), importado para este processo
$vswhere = 'C:\Program Files (x86)\Microsoft Visual Studio\Installer\vswhere.exe'
$vs = & $vswhere -products * -latest -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
if (-not $vs) { throw 'Compilador C++ da Microsoft nao encontrado.' }
# O vcvars64 procura o vswhere.exe pelo PATH
$env:PATH = "$(Split-Path $vswhere);$env:PATH"
cmd /c "`"$vs\VC\Auxiliary\Build\vcvars64.bat`" >nul && set" | ForEach-Object {
    $k, $v = $_ -split '=', 2
    if ($k -and $v) { Set-Item -LiteralPath "env:$k" -Value $v }
}

# Ferramentas portateis
$git = (Get-ChildItem "$tc\git" -Recurse -Filter git.exe | Where-Object FullName -like '*\cmd\*' | Select-Object -First 1).DirectoryName
$cmake = (Get-ChildItem "$tc\cmake" -Recurse -Filter cmake.exe | Select-Object -First 1).DirectoryName
$env:PATH = "$git;$cmake;$tc\ninja;$env:PATH"
# Evita que um VitaSDK instalado mude este build para o Vita
Remove-Item env:VITASDK -ErrorAction SilentlyContinue

# Studio desligado: opcional e com dependencias sem versao fixa
cmake -S $src -B $build -G Ninja "-DCMAKE_BUILD_TYPE=$Config" -DCMAKE_C_COMPILER=cl -DCMAKE_CXX_COMPILER=cl -DPS2X_BUILD_STUDIO=OFF "-DPS2X_MSVC_ARCH=$Arch"
if ($LASTEXITCODE) { throw "Falha na configuracao (codigo $LASTEXITCODE)" }
cmake --build $build --parallel $Jobs
if ($LASTEXITCODE) { throw "Falha na compilacao (codigo $LASTEXITCODE)" }

'BUILD OK'
Get-ChildItem $build -Recurse -Filter *.exe | Where-Object FullName -notmatch 'CMakeFiles|_deps' |
    ForEach-Object { "$($_.FullName) $([math]::Round($_.Length/1MB,1)) MB" }
