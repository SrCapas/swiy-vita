<#
.SYNOPSIS
  Compila no PC o jogo convertido inteiro (com contador de instrucoes) e liga com o PS2Recomp.
.DESCRIPTION
  Usa ninja: se o PC desligar, rode de novo que continua de onde parou. Rode antes tools\Build-PS2Recomp.ps1.
  Entrada out\ps2\convert\generated-pc (criada com -Convert). Saida build\game-pc\bin\scarface.exe. Nada sai do PC.
.PARAMETER Convert
  Converte o jogo de novo antes de compilar. Sem isso, usa a conversao que ja existe.
#>
[CmdletBinding()]
param([switch]$Convert, [int]$Jobs = 2, [int]$BatchKB = 900)
$ErrorActionPreference = 'Stop'
$root = Split-Path $PSScriptRoot -Parent
$conv = "$root\out\ps2\convert"; $gen = "$conv\generated-pc"
$b = "$root\build\ps2recomp-win"; $rt = "$root\third_party\PS2Recomp\ps2xRuntime"
$o = "$root\build\game-pc"; $null = New-Item -ItemType Directory -Force $o, "$o\bin", "$o\unit"

if ($Convert) {
    $toml = [IO.File]::ReadAllText("$conv\game.toml")
    $old = 'out/ps2/convert/generated"'
    if (-not $toml.Contains($old)) { throw 'saida nao encontrada em game.toml' }
    [IO.File]::WriteAllText("$conv\game-pc.toml", $toml.Replace($old, 'out/ps2/convert/generated-pc"'))
    cmd /c "`"$b\ps2xRecomp\ps2_recomp.exe`" `"$conv\game-pc.toml`" > `"$conv\recomp-pc.log`" 2> `"$conv\recomp-pc.err`""
    "conversao codigo=$LASTEXITCODE"
    if ($LASTEXITCODE) { throw 'Falha na conversao' }
    Remove-Item "$o\table.cpp" -ErrorAction SilentlyContinue
}
if (-not (Test-Path "$gen\register_functions.cpp")) { throw 'Rode com -Convert na primeira vez' }

# So grava quando o conteudo muda, para o ninja nao refazer o que ja esta pronto
function Set-IfChanged($path, $text) {
    if (-not (Test-Path $path) -or [IO.File]::ReadAllText($path) -cne $text) { [IO.File]::WriteAllText($path, $text) }
}

# Tabela de funcoes como dados: o original e um construtor de 36 MB, pesado demais para o compilador
if (-not (Test-Path "$o\table.cpp")) {
    $ids = New-Object 'Collections.Generic.Dictionary[string,int]'; $names = New-Object 'Collections.Generic.List[string]'
    $slots = New-Object Text.StringBuilder; $owners = New-Object Text.StringBuilder; $head = New-Object 'Collections.Generic.List[string]'
    $n = 0; $seen = 0
    foreach ($l in [IO.File]::ReadLines("$gen\register_functions.cpp")) {
        $t = $l.TrimStart()
        if ($t.StartsWith('g_ps2RecompiledFunctionTable[')) {
            $seen++
            $e = $t.IndexOf(']'); $s = $t.IndexOf(';')
            $slot = $t.Substring(29, $e - 29); $name = $t.Substring($e + 4, $s - $e - 4)
            $id = 0
            if (-not $ids.TryGetValue($name, [ref]$id)) { $id = $names.Count; $ids.Add($name, $id); $names.Add($name) }
            $null = $slots.Append($slot).Append(','); $null = $owners.Append($id).Append(',')
            if (++$n % 64 -eq 0) { $null = $slots.Append("`n"); $null = $owners.Append("`n") }
        }
        elseif ($seen -eq 0 -and -not $l.StartsWith('namespace') -and -not $l.StartsWith('struct') -and -not $t.StartsWith('GeneratedFunctionTableInitializer()')) { $head.Add($l) }
    }
    if ($names.Count -gt 65535) { throw 'funcoes demais para indices de 16 bits' }
    $body = ($head -join "`n") + "`nnamespace {`nconst PS2Runtime::RecompiledFunction kFns[] = {`n" + ($names -join ",`n") + "};`n" +
        "const uint32_t kSlots[] = {`n$slots};`nconst uint16_t kOwners[] = {`n$owners};`n" +
        "static_assert(sizeof(kSlots) / 4 == $n && sizeof(kOwners) / 2 == $n);`n" +
        "struct Init { Init() { for (uint32_t i = 0; i < $($n)u; ++i) g_ps2RecompiledFunctionTable[kSlots[i]] = kFns[kOwners[i]]; } };`nconst Init g_init;`n}`n"
    [IO.File]::WriteAllText("$o\table.cpp", $body)
    "tabela: $n entradas, $($names.Count) funcoes"
}

# Lotes de arquivos, para o custo dos cabecalhos nao dominar
Set-IfChanged "$o\pch.h" (@('ps2_runtime_macros.h', 'ps2_runtime.h', 'ps2_recompiled_functions.h', 'ps2_recompiled_stubs.h', 'ps2_syscalls.h', 'ps2_stubs.h' |
    ForEach-Object { "#include `"$_`"" }) -join "`n")
Set-IfChanged "$o\pch.cpp" "#include `"pch.h`"`n"
$units = New-Object 'Collections.Generic.List[string]'; $cur = New-Object 'Collections.Generic.List[string]'; $size = 0
$files = @((New-Object IO.DirectoryInfo $gen).GetFiles('*.cpp') | Where-Object Name -ne 'register_functions.cpp' | Sort-Object Name)
foreach ($f in $files + $null) {
    if ($cur.Count -and ($null -eq $f -or $size + $f.Length -gt $BatchKB * 1KB)) {
        $u = 'u{0:d4}' -f $units.Count
        Set-IfChanged "$o\unit\$u.cpp" ("#include `"pch.h`"`n" + ($cur -join "`n") + "`n")
        $units.Add($u); $cur.Clear(); $size = 0
    }
    if ($f) { $cur.Add("#include `"$($f.Name)`""); $size += $f.Length }
}
"$($files.Count) arquivos em $($units.Count) lotes"

# Bibliotecas e cabecalhos: os mesmos do executavel do PS2Recomp
$nj = [IO.File]::ReadAllLines("$b\build.ninja")
$at = [Array]::FindIndex($nj, [Predicate[string]] { param($l) $l.StartsWith('build ps2xRuntime\ps2EntryRunner.exe:') })
$libs = ($nj[$at..($at + 12)] | Where-Object { $_ -match '^\s+LINK_LIBRARIES = ' }) -replace '^\s+LINK_LIBRARIES = ', ''
$at = [Array]::FindIndex($nj, [Predicate[string]] { param($l) $l.Contains('ps2EntryRunner.dir\Unity\unity_0_cxx.cxx.obj:') })
$incs = ($nj[$at..($at + 6)] | Where-Object { $_ -match '^\s+INCLUDES = ' }) -replace '^\s+INCLUDES = ', ''
if (-not $libs -or -not $incs) { throw 'build.ninja do PS2Recomp em formato inesperado' }

# O PS2Recomp foi compilado com estas mesmas opcoes nos testes; as duas partes precisam combinar
$defs = '/DPS2X_SCALAR_GPR=1 /DPS2X_CHECKPOINT_BATCH=256 /DPS2X_COUNT_INSNS=1 /DGRAPHICS_API_OPENGL_33 /DPLATFORM_DESKTOP /DNDEBUG'
$cl = "cl /nologo /c /std:c++20 /EHsc /MD /O2 /Gy /GS- /arch:AVX /bigobj /w $defs /I`"$gen`" /I`"$o`" $incs"
$q = { param($p) ($p -replace '\\', '/') -replace ':', '$:' }
$oo = & $q $o; $src = & $q $rt; $lib = & $q $b
$objs = ($units | ForEach-Object { "$oo/unit/$_.obj" }) + "$oo/pch.obj", "$oo/table.obj", "$oo/main.obj", "$oo/panel.obj"
$w = @('ninja_required_version = 1.5', "cl = $cl",
    'rule pch', "  command = `$cl /Yc`"pch.h`" /Fp`"$o\pch.pch`" /Fo`$out `$in", '  description = cabecalhos',
    'rule cc', "  command = `$cl /Yu`"pch.h`" /Fp`"$o\pch.pch`" /Fo`$out `$in", '  description = $in',
    'rule plain', '  command = $cl $extra /Fo$out $in', '  description = $in',
    'rule link', "  command = cmd /c cd /d `"$b`" && link /nologo /OUT:`$out /MACHINE:X64 /INCREMENTAL:NO /SUBSYSTEM:CONSOLE /LTCG /OPT:REF @`$out.rsp", '  rspfile = $out.rsp',
    "  rspfile_content = `$in_newline $libs", '  description = ligando',
    "build $oo/pch.obj | $oo/pch.pch: pch $oo/pch.cpp | $oo/pch.h",
    "build $oo/table.obj: plain $oo/table.cpp",
    "build $oo/main.obj: plain $src/src/main.cpp", '  extra = /DPS2X_ENABLE_DEBUG_UI=1',
    "build $oo/panel.obj: plain $src/src/lib/ps2_debug_panel.cpp", '  extra = /DPS2X_ENABLE_DEBUG_UI=1')
$w += $units | ForEach-Object { "build $oo/unit/$_.obj: cc $oo/unit/$_.cpp | $oo/pch.pch" }
$w += "build $oo/bin/scarface.exe: link $($objs -join ' ') | $lib/ps2xRuntime/ps2_runtime.lib"
Set-IfChanged "$o\build.ninja" (($w -join "`n") + "`n")

$vswhere = 'C:\Program Files (x86)\Microsoft Visual Studio\Installer\vswhere.exe'
$vs = & $vswhere -products * -latest -property installationPath
$env:PATH = "$(Split-Path $vswhere);$env:PATH"; Remove-Item env:CL -ErrorAction SilentlyContinue
cmd /c "`"$vs\VC\Auxiliary\Build\vcvars64.bat`" >nul && set" | ForEach-Object {
    $k, $v = $_ -split '=', 2; if ($k -and $v) { Set-Item -LiteralPath "env:$k" -Value $v }
}
# -k 0: um lote com erro nao impede os outros
cmd /c "`"$root\toolchain\ninja\ninja.exe`" -C `"$o`" -j $Jobs -k 0 > `"$o\build.log`" 2>&1"
$code = $LASTEXITCODE; "compilacao codigo=$code"
if ($code) { Select-String "$o\build.log" -Pattern 'error|FAILED' | Select-Object -First 12 | ForEach-Object { $_.Line.Substring(0, [math]::Min(260, $_.Line.Length)) }; exit 1 }
Copy-Item "$b\ps2xRuntime\*.dll" "$o\bin" -Force
Get-Item "$o\bin\scarface.exe" | ForEach-Object { "$($_.FullName) $([math]::Round($_.Length/1MB)) MB" }
