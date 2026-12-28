<#
.SYNOPSIS
  Monta o programa convertido pelo PS2RC: -Target pc (executavel de Windows) ou -Target vita (.vpk). Nao usa WSL, bash nem make.
.DESCRIPTION
  Faz o mesmo que mk\build.sh do PS2RC. Etapas:
    1. copia do nucleo em <BuildDir>\core, com os ajustes de <Pack>\core-edits\*.json (cada "old" tem de existir uma unica vez);
    2. prepare_gen + layout_apply sobre a traducao ([build] translation do pack.toml);
    3. fontes em <BuildDir>\hle: nucleo, plataforma, pack ([build] sources), src\*.c e, no PC, src\win;
    4. hle_bind.h, hle_pack.h, r5900_rt.h; compilacao em paralelo; ligacao (e, no Vita, eboot.bin e .vpk).
  Incremental: um objeto so e reaproveitado se o comando, o compilador e todos os arquivos que ele leu forem os mesmos.
  Qualquer etapa que falhe interrompe o script e mostra a saida dela (codigo de saida 1).
  Based on PS2RC by SandstoneDev (mk/build.sh) - https://github.com/SandstoneDev/PS2RC
.PARAMETER Work
  Pasta {work} do pack.toml. Padrao: PS2RC_WORK ou out\ps2rc.
.PARAMETER ExtraSources
  Pastas de fontes alem das do pack. Padrao: src, somente para o pack padrao (Scarface).
.PARAMETER GenEe
  Opcoes extras do compilador so para o codigo convertido do jogo (Y_GEN_EE do build.sh).
.PARAMETER Audio
  Compila tambem audio_sources do pack e o modelo do SPU2 (AUDIO=1 do build.sh).
.PARAMETER Lto
 Otimiza tudo junto na ligacao (no PC, so para conferir que o jogo nao muda); as funcoes pequenas entram em quem as chama. Demora minutos.
.PARAMETER Beside
  O desenho de um quadro ao lado do jogo do seguinte, em outros nucleos (src\scar_beside.c). Para usar: as opcoes --beside do programa. Use outra -BuildDir.
.PARAMETER Tags
  Montagem de medicao: cada funcao convertida deixa uma marca (src\scar_tag.h), lida por --probe-pc. Mais lenta; use outra -BuildDir.
.PARAMETER Count
  So no PC: a partida grava branch-counts.txt (para que lado vai cada desvio); tools\make_branches.py junta varias partidas. Use outra -BuildDir.
.PARAMETER Branches
  Arquivo de make_branches.py: o compilador poe o caminho comum em linha reta e tira do meio o que nunca roda; liga tambem a pilha alinhada e, no Vita, -fno-schedule-insns.
  No Vita, sem este parametro, vale branches.txt de -OrderDir, se existir. 'none' desliga tudo isso.
.PARAMETER Saves
  drop (padrao): tira as gravacoes de registros na pilha do jogo que ninguem le de volta (tools\drop_saves.py); keep: deixa.
.PARAMETER PgoRecord
  So no Vita: a montagem grava em ux0:data/scarfacewiy/logs/pgo-a.bin e pgo-b.bin, uma vez por minuto, quanto cada caminho rodou. Mais lenta; use outra -BuildDir.
.PARAMETER PgoUse
  Um pgo-*.bin trazido do Vita (ou uma pasta com eles): o compilador usa as contagens. As mesmas fontes convertidas e os mesmos ajustes da montagem
  que gravou; uma funcao que mudou so perde o perfil dela.
#>
[CmdletBinding()]
param(
    [ValidateSet('pc', 'vita')][string]$Target = 'pc',
    [switch]$Clean,
    [ValidateRange(1, 64)][int]$Jobs = 10,
    [string]$Pack, [string]$BuildDir, [string]$Work, [string]$CoreEdits, [string[]]$ExtraSources,
    [string]$GenEe = '', [string[]]$Defines = @(), [switch]$Audio, [switch]$Lto, [switch]$Beside, [switch]$Tags, [switch]$Count, [string]$Branches, [switch]$PgoRecord, [string]$PgoUse, [string]$OrderDir, [ValidateSet('drop', 'keep')][string]$Saves = 'drop', [string]$BuildId
)
$ErrorActionPreference = 'Stop'
Set-StrictMode -Version 2
$R = Split-Path $PSScriptRoot -Parent
$srcCore = "$R\third_party\ffxii-vita-ref\PS2RC-Vita-custom"
$py = "$R\toolchain\python\python.exe"
$pcBin = "$R\toolchain\w64devkit\bin"
$sdk = "$R\toolchain\vitasdk"
$defaultPack = "$R\ps2rc-pack\SLUS-21111_v1.00"
$utf8 = New-Object Text.UTF8Encoding $false
$clock = [Diagnostics.Stopwatch]::StartNew()
$lock = $null

function Say([string]$t) { Write-Host ('[{0,6:0.0} s] {1}' -f $clock.Elapsed.TotalSeconds, $t) }
function Fwd([string]$p) { $p.Replace('\', '/') }
function Full([string]$p) { $ExecutionContext.SessionState.Path.GetUnresolvedProviderPathFromPSPath($p) }

# ---------------------------------------------------------------- processos
function Quote-Arg([string]$a) {                             # regra de argumentos do Windows
    if ($a -ne '' -and $a -notmatch '[\s"]') { return $a }
    $b = [regex]::Replace($a, '(\\*)"', '$1$1\"')
    '"' + [regex]::Replace($b, '(\\+)$', '$1$1') + '"'
}
function Start-Tool([string]$exe, [string[]]$argv, [string]$cwd) {
    $i = New-Object Diagnostics.ProcessStartInfo
    $i.FileName = $exe
    $i.Arguments = (@($argv | ForEach-Object { Quote-Arg $_ }) -join ' ')
    $i.WorkingDirectory = $cwd
    $i.UseShellExecute = $false
    $i.CreateNoWindow = $true
    $i.RedirectStandardOutput = $true
    $i.RedirectStandardError = $true
    $p = [Diagnostics.Process]::Start($i)
    @{ P = $p; Out = $p.StandardOutput.ReadToEndAsync(); Err = $p.StandardError.ReadToEndAsync() }
}
function Stop-WithOutput([string]$what, [string]$text) {
    $l = @($text -split "`r?`n" | Where-Object { $_ -ne '' })
    if ($l.Count -gt 60) { $l = @($l[0..39]) + "... ($($l.Count - 60) linhas omitidas) ..." + @($l[($l.Count - 20)..($l.Count - 1)]) }
    throw ("FALHOU: $what`n" + ($l -join "`n"))
}
function Run([string]$what, [string]$exe, [string[]]$argv, [string]$cwd) {
    $t = Start-Tool $exe $argv $cwd
    $t.P.WaitForExit()
    $o = $t.Out.Result + $t.Err.Result
    if ($t.P.ExitCode -ne 0) { Stop-WithOutput "$what (codigo $($t.P.ExitCode))" $o }
    $o
}

# ---------------------------------------------------------------- arquivos
function Write-IfChanged([string]$path, [string]$text) {
    if ([IO.File]::Exists($path) -and [IO.File]::ReadAllText($path) -ceq $text) { return }
    [IO.File]::WriteAllText($path, $text, $utf8)
}
$sha = [Security.Cryptography.SHA256]::Create()
function Hash-Text([string]$t) { [BitConverter]::ToString($sha.ComputeHash($utf8.GetBytes($t))).Replace('-', '').ToLowerInvariant() }
function Hash-File([string]$p) { [BitConverter]::ToString($sha.ComputeHash([IO.File]::ReadAllBytes($p))) }
function Stamp([string]$p) {                                 # tamanho e hora de um arquivo ('-' = nao existe)
    $f = New-Object IO.FileInfo $p
    if ($f.Exists) { "$($f.Length)|$($f.LastWriteTimeUtc.Ticks)" } else { '-' }
}
function Copy-IfChanged([string]$from, [string]$to) {        # compara o conteudo: a hora do destino so muda se ele mudar
    if ([IO.File]::Exists($to)) {
        if ((New-Object IO.FileInfo $from).Length -eq (New-Object IO.FileInfo $to).Length -and (Hash-File $from) -eq (Hash-File $to)) { return }
    }
    [IO.File]::WriteAllBytes($to, [IO.File]::ReadAllBytes($from))
}

# ---------------------------------------------------------------- ajustes do nucleo
function Apply-CoreEdits([string]$dir, [string]$core) {
    $n = 0
    if (-not (Test-Path $dir)) { return 0 }
    foreach ($j in Get-ChildItem "$dir\*.json" | Sort-Object Name) {
        try { $list = [IO.File]::ReadAllText($j.FullName) | ConvertFrom-Json } catch { throw "FALHOU: $($j.Name) nao e JSON valido: $_" }
        $k = 0
        foreach ($e in @($list)) {
            $k++
            $id = "$($j.Name) ajuste $k"
            foreach ($f in 'file', 'old', 'new', 'why') {
                if (-not $e.PSObject.Properties[$f] -or $e.$f -isnot [string]) { throw "FALHOU: ${id}: falta o texto '$f'" }
            }
            $p = [IO.Path]::GetFullPath("$core\$($e.file)")
            if (-not $p.StartsWith("$core\", 'OrdinalIgnoreCase')) { throw "FALHOU: ${id}: $($e.file) fica fora do nucleo" }
            if (-not [IO.File]::Exists($p)) { throw "FALHOU: ${id}: o nucleo nao tem $($e.file)" }
            $t = [IO.File]::ReadAllText($p)
            $old = $e.old.Replace("`r`n", "`n"); $new = $e.new.Replace("`r`n", "`n")
            if ($t.Contains("`r`n")) { $old = $old.Replace("`n", "`r`n"); $new = $new.Replace("`n", "`r`n") }
            $c = 0; $at = -1
            if ($old -ne '') {
                $i = $t.IndexOf($old, [StringComparison]::Ordinal)
                while ($i -ge 0) { $c++; $at = $i; $i = $t.IndexOf($old, $i + 1, [StringComparison]::Ordinal) }
            }
            if ($c -ne 1) { throw "FALHOU: ${id}: o texto 'old' aparece $c vezes em $($e.file) (tem de ser 1)" }
            [IO.File]::WriteAllText($p, $t.Substring(0, $at) + $new + $t.Substring($at + $old.Length), $utf8)
            $n++
        }
    }
    $n
}

# ---------------------------------------------------------------- compilacao incremental
$stampCache = @{}
function Cached-Stamp([string]$p) {
    $s = $stampCache[$p]
    if ($null -eq $s) { $s = Stamp $(if ([IO.Path]::IsPathRooted($p)) { $p } else { "$B\$p" }); $stampCache[$p] = $s }
    $s
}
function Test-Fresh($u) {
    if (-not [IO.File]::Exists("$B\$($u.Obj)") -or -not [IO.File]::Exists("$B\$($u.Obj).key")) { return $false }
    $l = [IO.File]::ReadAllLines("$B\$($u.Obj).key")
    if ($l.Length -lt 2 -or $l[0] -cne $u.Key) { return $false }
    for ($i = 1; $i -lt $l.Length; $i++) {
        $f = $l[$i].Split('|', 2)                            # arquivo|tamanho|hora
        if ((Cached-Stamp $f[0]) -cne $f[1]) { return $false }
    }
    $true
}
function Read-Deps([string]$d) {
    $t = [IO.File]::ReadAllText($d) -replace '\\\r?\n', ' '
    $t = $t.Substring($t.IndexOf(': ') + 2)
    foreach ($m in [regex]::Matches($t, '(?:\\ |\S)+')) { $m.Value.Replace('\ ', ' ') }
}
# $units: Src, Obj, Args (sem -c/-o), Key. Compila os desatualizados; devolve quantos.
function Compile([string]$cc, $units) {
    $todo = New-Object Collections.Queue
    foreach ($u in $units) { if (-not (Test-Fresh $u)) { $todo.Enqueue($u) } }
    $n = $todo.Count
    if (-not $n) { return 0 }
    $run = New-Object Collections.ArrayList
    $bad = New-Object Collections.ArrayList
    $warn = 0; $done = 0; $next = 30
    while ($run.Count -or ($todo.Count -and -not $bad.Count)) {
        while ($todo.Count -and $run.Count -lt $Jobs -and -not $bad.Count) {
            $u = $todo.Dequeue()
            foreach ($x in $u.Obj, "$($u.Obj).key") { if ([IO.File]::Exists("$B\$x")) { [IO.File]::Delete("$B\$x") } }
            # as horas das fontes sao lidas ANTES: uma fonte trocada durante a compilacao refaz o objeto na vez seguinte
            $before = @{}
            foreach ($h in $script:watched) { $before[$h] = Stamp "$B\$h" }
            $before[$u.Src] = Stamp "$B\$($u.Src)"
            $t = Start-Tool $cc ($u.Args + @('-MMD', '-MF', "$($u.Obj).d", '-c', $u.Src, '-o', $u.Obj)) $B
            $t.U = $u; $t.Before = $before
            [void]$run.Add($t)
        }
        Start-Sleep -Milliseconds 15
        foreach ($t in @($run)) {
            if (-not $t.P.HasExited) { continue }
            $t.P.WaitForExit()
            $o = $t.Out.Result + $t.Err.Result
            [void]$run.Remove($t)
            $done++
            if ($o) { [IO.File]::AppendAllText("$B\compile.log", "== $($t.U.Src)`n$o`n") }
            $warn += [regex]::Matches($o, 'warning:').Count
            if ($t.P.ExitCode -ne 0) { [void]$bad.Add("== $($t.U.Src)`n$o"); continue }
            $k = @($t.U.Key)
            foreach ($f in Read-Deps "$B\$($t.U.Obj).d") {
                $s = $t.Before[$f]
                if (-not $s) { $s = Cached-Stamp $f }
                $k += "$f|$s"
            }
            [IO.File]::WriteAllLines("$B\$($t.U.Obj).key", [string[]]$k)
        }
        if ($clock.Elapsed.TotalSeconds -gt $next) { Say "  compilados $done de $n"; $next = $clock.Elapsed.TotalSeconds + 30 }
    }
    if ($bad.Count) { Stop-WithOutput "compilacao ($($bad.Count) arquivos; tudo em $B\compile.log)" ($bad -join "`n") }
    if ($warn) { Say "  $warn avisos do compilador em $B\compile.log" }
    $n
}
function Unit([string]$src, [string]$obj, [string[]]$argv) {
    @{ Src = $src; Obj = $obj; Args = $argv; Key = Hash-Text "$ccId`n$headerNames`n$($argv -join "`n")" }
}
function Write-Rsp([string]$path, [string[]]$items) {        # arquivo @resposta do gcc
    [IO.File]::WriteAllLines($path, [string[]]@($items | ForEach-Object {
        $x = $_.Replace('\', '\\').Replace('"', '\"'); if ($x -match '\s') { "`"$x`"" } else { $x } }))
}

try {
    if (-not $Pack) { $Pack = $defaultPack }
    $Pack = (Full $Pack).TrimEnd('\')
    if (-not (Test-Path "$Pack\pack.toml")) { throw "FALHOU: nao existe $Pack\pack.toml" }
    if (-not $PSBoundParameters.ContainsKey('ExtraSources')) { $ExtraSources = @(if ($Pack -eq $defaultPack) { "$R\src" }) }
    if (-not $CoreEdits) { $CoreEdits = "$Pack\core-edits" }
    if (-not $Work) { $Work = if ($env:PS2RC_WORK) { $env:PS2RC_WORK } else { "$R\out\ps2rc" } }
    $Work = Full $Work
    if (-not $BuildDir) { $BuildDir = "$R\out\ps2rc\build-$Target" }
    $B = (Full $BuildDir).TrimEnd('\')
    $OrderDir = if ($OrderDir) { (Full $OrderDir).TrimEnd('\') } else { "$R\out\ps2rc\ordem" }     # order.ld, inline.txt e branches.txt
    $plat = if ($Target -eq 'pc') { 'host' } else { 'vita' }     # nome da subpasta das fontes, como no build.sh
    $marker = "$B\.ps2rc-build"

    if ($Clean -and (Test-Path $B)) {
        if (-not (Test-Path $marker)) { throw "FALHOU: -Clean: $B nao foi criada por este script (falta .ps2rc-build)" }
        Remove-Item -Recurse -Force -Confirm:$false $B
    }
    if ((Test-Path $B) -and -not (Test-Path $marker) -and @(Get-ChildItem $B -Force).Count) { throw "FALHOU: $B ja existe e nao e uma pasta de montagem" }
    [void](New-Item -ItemType Directory -Force "$B\gen", "$B\gen_prep", "$B\hle\rt", "$B\obj\gen", "$B\obj\hle")
    [IO.File]::WriteAllText($marker, "$Target`n")
    try { $lock = [IO.File]::Open("$B\.lock", 'OpenOrCreate', 'ReadWrite', 'None') } catch { throw "FALHOU: outra montagem esta usando $B" }
    [IO.File]::WriteAllText("$B\compile.log", '')

    $env:PATH = "$pcBin;$sdk\bin;$env:PATH"
    $env:VITASDK = $sdk
    $env:PS2RC_WORK = $Work
    if (-not $env:PS2RC_LOCAL) { $env:PS2RC_LOCAL = "$B\no-local.toml" }     # nenhum local.toml e necessario

    # ------------------------------------------------------------ 1. nucleo
    $core = "$B\core"
    & "$env:SystemRoot\System32\robocopy.exe" $srcCore $core /MIR /XD .git .github __pycache__ games gui docs tests /NFL /NDL /NJH /NJS /NP /R:2 /W:1 | Out-Null
    if ($LASTEXITCODE -ge 8) { throw "FALHOU: copia do nucleo (robocopy $LASTEXITCODE)" }
    $global:LASTEXITCODE = 0
    $nEdits = Apply-CoreEdits $CoreEdits $core
    Say "nucleo copiado, $nEdits ajustes aplicados"

    # ------------------------------------------------------------ valores do pack
    $code = @'
import sys, json, os
sys.path.insert(0, sys.argv[1])
from ps2rc import pack
p = pack.load(sys.argv[2])
out = {"PACK_NAME": p.name}
for var, key, is_path in pack.SHELL_VARS:
    v = p.get(key)
    many = isinstance(v, list)
    items = [] if v is None or v == "" else v if many else [v]
    r = []
    for x in items:
        x = str(x)
        if is_path and many and "=" in x:
            k, q = x.split("=", 1)
            r.append(k + "=" + p.expand(q))
        else:
            r.append(p.expand(x) if is_path else x)
    out[var] = r
out["VITA_TITLEID"] = p.get("id.vita_titleid") or "PSRC00001"
st = os.path.join(out["PACK_TRANS"][0], "stats.json") if out["PACK_TRANS"] else ""
if not os.path.exists(st):
    sys.exit("nao ha traducao: falta %s ([build] translation)" % (st or "o valor"))
s = json.load(open(st, encoding="utf-8"))
out["VARIANT"] = s.get("variant") or ""
out["TRANS_NAME"] = "%s,%s,exempt=%d" % (s.get("variant"), (s.get("function_set") or "v1").replace("\\", "/").split("/")[-1], len((s.get("exempt") or {}).get("main", [])))
print(json.dumps(out))
'@
    $V = Run 'leitura do pack.toml' $py @('-B', '-X', 'utf8', '-c', $code, $core, $Pack) $B | ConvertFrom-Json
    function One([string]$n) { $x = @($V.$n); if ($x.Count) { [string]$x[0] } else { '' } }
    $trans = One PACK_TRANS
    $hooks = One PACK_HOOKS
    if (-not [IO.File]::Exists($hooks)) { throw "FALHOU: nao existe a lista de ganchos $hooks" }
    if ($Beside) {                                           # o desenho ao lado do jogo tem ganchos proprios
        $more = "$Pack\hooks_beside.def"
        if (-not [IO.File]::Exists($more)) { throw "FALHOU: -Beside precisa de $more" }
        Write-IfChanged "$B\hooks_all.def" ([IO.File]::ReadAllText($hooks).Replace("`r`n", "`n") + "`n" + [IO.File]::ReadAllText($more).Replace("`r`n", "`n"))
        $hooks = "$B\hooks_all.def"
    }
    $maskbase = $V.VARIANT -clike 'v5s4*'
    $yHdr = One PACK_Y_HDR
    $layout = One PACK_LAYOUT
    $alias = One PACK_ALIAS; if (-not $alias) { $alias = 'call' }

    # ------------------------------------------------------------ 2. unidades geradas
    $pg = @("$core\ps2rc\pipeline\prepare_gen.py", $trans, $hooks, "$B\gen_prep")
    $inputs = @("$core\ps2rc\pipeline\prepare_gen.py", "$core\ps2rc\pipeline\layout_apply.py", $hooks)
    $dirs = @($trans)
    $pd = One PACK_PATCH_DIR
    if ($pd) { if (-not (Test-Path $pd)) { throw "FALHOU: patch_dir $pd nao existe" }; $pg += $pd; $dirs += $pd }
    foreach ($o in @(@('--trapset', 'PACK_TRAPSET'), @('--textpatch', 'PACK_TEXTPATCH'), @('--zones', 'PACK_ZONES'), @('--native', 'PACK_NATIVES'), @('--sites', 'PACK_SITES'))) {
        $f = One $o[1]
        if ($f) { if (-not [IO.File]::Exists($f)) { throw "FALHOU: $($o[1]): nao existe $f" }; $pg += $o[0], $f; $inputs += $f }
    }
    $pg += '--fix-mfc0'
    foreach ($c in @($V.PACK_CALLFLUSH)) { $pg += '--callflush', $c }
    $la = @("$core\ps2rc\pipeline\layout_apply.py", "$B\gen_prep", "$B\gen")
    if ($layout) { $la += '--cold', "$layout\cold.txt"; $inputs += "$layout\cold.txt" }
    if ($Count) { if ($Target -ne 'pc') { throw 'FALHOU: -Count e so para o PC' }; $la += '--instrument', "$B\map.txt"; $ExtraSources += "$R\tools\profile"; $Defines += 'HLE_GPROF' }
    if (-not $Branches -and $Target -eq 'vita' -and [IO.File]::Exists("$OrderDir\branches.txt")) { $Branches = "$OrderDir\branches.txt" }
    if (($PgoRecord -or $PgoUse) -and $Target -ne 'vita') { throw 'FALHOU: -PgoRecord e -PgoUse sao so para o Vita' }
    if ($PgoRecord) { $ExtraSources += "$R\tools\profile-vita" }
    if ($Branches -and $Branches -ne 'none') { $Branches = Full $Branches; if (-not [IO.File]::Exists($Branches)) { throw "FALHOU: -Branches: nao existe $Branches" }; $la += '--branches', "$B\branches.txt"; $inputs += $Branches, "$R\tools\make_branches.py" } else { $Branches = '' }
    $inl = "$OrderDir\inline.txt"; $inl = if (($Lto -or $PgoRecord -or $PgoUse) -and (Test-Path $inl)) { $inl } else { '' }
    if ($inl) { $inputs += $inl }
    $sig = @($pg) + $la + $(if ($Tags) { 'tags 1' }) + $(if ($Branches) { 'pilha 1' }) + $(if ($Saves -eq 'drop') { 'saves 1 ' + (Hash-File "$R\tools\drop_saves.py") }) + $(if ($Beside) { 'beside ' + (Hash-File "$R\tools\mark_stores.py") })
    foreach ($f in $inputs) { $sig += "$f " + (Hash-File $f) }
    foreach ($d in $dirs) { foreach ($f in Get-ChildItem $d -File | Sort-Object Name) { $sig += "$($f.FullName)|$($f.Length)|$($f.LastWriteTimeUtc.Ticks)" } }
    $sigHash = Hash-Text ($sig -join "`n")
    $genNow = { (@(Get-ChildItem "$B\gen" -File | Sort-Object Name | ForEach-Object { "$($_.Name)|$($_.Length)|$($_.LastWriteTimeUtc.Ticks)" }) -join "`n") }
    $genStamp = "$B\gen.stamp"
    if ([IO.File]::Exists($genStamp) -and [IO.File]::ReadAllText($genStamp) -ceq "$sigHash`n$(& $genNow)") {
        Say 'codigo convertido: sem mudancas'
    } else {
        if ([IO.File]::Exists($genStamp)) { [IO.File]::Delete($genStamp) }
        $o = Run 'prepare_gen (ganchos e pontos seguros)' $py (@('-B', '-X', 'utf8') + $pg) $B
        Say $o.Trim()
        if ($Branches) { Say (Run 'make_branches fit' $py @('-B', '-X', 'utf8', "$R\tools\make_branches.py", 'fit', "$B\branches.txt", $Branches, "$B\gen_prep") $B).Trim() }
        $o = Run 'layout_apply' $py (@('-B', '-X', 'utf8') + $la) $B
        Say $o.Trim()
        if ($Branches) {                                         # a pilha do jogo anda de 16 em 16 bytes: sem isso, cada registro de 128 bits guardado nela faz a conta de novo. O PC confere
            $n = 0; $re = [regex]'(?m)^    const R5900Mem m_ = \{c->ram, c->ram_mask\};$'
            foreach ($g in Get-ChildItem "$B\gen" -Filter *.c) {
                if ($g.Name -cnotmatch '^(main|ov\d+)_') { continue }
                $parts = [regex]::Split([IO.File]::ReadAllText($g.FullName), '(?m)(?=^(?:__attribute__\(\(cold\)\) )?void )'); $any = 0
                for ($i = 0; $i -lt $parts.Length; $i++) {
                    if ($parts[$i] -cmatch '(?m)^    int32_t [^\n]*\br29 = \(int32_t\)c->r\[29\]' -and $parts[$i] -cmatch 'rmb_[sl]q\([^\n]*r29\)') {
                        $say = if ($Target -eq 'pc') { 'rt_fatal(c, "stack", (uint32_t)r31_, (uint32_t)r29)'.Replace('(uint32_t)r31_', '(uint32_t)c->r[31].d[0]') } else { '__builtin_unreachable()' }
                        $parts[$i] = $re.Replace($parts[$i], "`$0`n    if (r29 & 15) $say;", 1); $any++
                    }
                }
                if ($any) { $n += $any; [IO.File]::WriteAllText($g.FullName, ($parts -join ''), $utf8) }
            }
            Say "pilha alinhada em $n funcoes"
        }
        if ($Saves -eq 'drop') { Say (Run 'drop_saves' $py @('-B', '-X', 'utf8', "$R\tools\drop_saves.py", "$B\gen") $B).Trim() }      # registros guardados na pilha do jogo que ninguem le
        if ($Beside) { Say (Run 'mark_stores' $py @('-B', '-X', 'utf8', "$R\tools\mark_stores.py", 'gen', "$B\gen") $B).Trim() }      # cada gravacao na memoria do jogo deixa uma marca
        if ($inl) {                                              # "extern inline": continua existindo sozinha, e o compilador a poe em quem a chama
            $want = New-Object 'Collections.Generic.HashSet[string]'; foreach ($x in [IO.File]::ReadAllLines($inl)) { if ($x) { [void]$want.Add($x) } }
            $n = 0; $re = [regex]'(?m)^void fn_([0-9a-f]{8})(?=\(R5900Ctx \*c\)\r?\n\{)'
            foreach ($g in Get-ChildItem "$B\gen" -Filter main_*.c) {
                $t = [IO.File]::ReadAllText($g.FullName)
                $t2 = $re.Replace($t, { param($m) if ($want.Contains($m.Groups[1].Value)) { "extern inline $($m.Value)" } else { $m.Value } })
                if ($t2 -cne $t) { $n++; [IO.File]::WriteAllText($g.FullName, $t2, $utf8) }
            }
            Say "funcoes para embutir: $($want.Count), em $n arquivos"
        }
        if ($Tags) {
            $n = 0; $re = [regex]'(?m)^(void fn_([0-9a-f]{8})(?:__guest)?\(R5900Ctx \*c\)\r?\n\{)'
            foreach ($g in Get-ChildItem "$B\gen" -Filter *.c) {
                if ($g.Name -cnotmatch '^(main|ov\d+)_') { continue }
                $t = [IO.File]::ReadAllText($g.FullName); $n += $re.Matches($t).Count
                [IO.File]::WriteAllText($g.FullName, "#include ""scar_tag.h""`n" + $re.Replace($t, '$1 SCAR_TAG(0x$2u);'), $utf8)
            }
            Copy-Item "$R\src\scar_tag.h" "$B\gen\scar_tag.h" -Force
            Say "marcas de medicao em $n funcoes"
        }
        [IO.File]::WriteAllText($genStamp, "$sigHash`n$(& $genNow)")
    }

    # ------------------------------------------------------------ 3. fontes do HLE
    $files = New-Object 'Collections.Generic.Dictionary[string,string]' ([StringComparer]::OrdinalIgnoreCase)
    function Add-File([string]$path, [string]$name) {
        if (-not [IO.File]::Exists($path)) { throw "FALHOU: falta a fonte $path" }
        if (-not $name) { $name = [IO.Path]::GetFileName($path) }
        if ($files.ContainsKey($name) -and $files[$name] -ne $path) { Write-Warning "$name de $path substitui o de $($files[$name])" }
        $files[$name] = $path
    }
    function Add-Dir([string]$d) {
        if (-not (Test-Path $d)) { throw "FALHOU: a pasta de fontes $d nao existe" }
        foreach ($s in $d, "$d\$plat") {
            if (Test-Path $s) { foreach ($f in Get-ChildItem $s -File | Sort-Object Name) { if ($f.Extension -cin '.c', '.h', '.S') { Add-File $f.FullName '' } } }
        }
    }
    Add-Dir "$core\hle\core"
    foreach ($d in @($V.PACK_SOURCES) + $ExtraSources) { if ($d) { Add-Dir (Full $d) } }
    Add-File "$core\runtime\r5900_rt.c" ''
    Add-File $hooks 'hooks.def'
    if ($Target -eq 'vita') {
        Add-Dir "$core\hle\vita"
        Add-File "$core\audio\audio_stretch.c" ''
        Add-File "$core\audio\audio_stretch.h" ''
        Add-File "$core\hle\host\hle_mcfs_host.c" ''
    } else {
        Add-File "$core\hle\host\hle_host.c" ''
        Add-File "$core\hle\host\hle_mcfs_host.c" ''
        if ($maskbase) { Add-File "$core\hle\host\rmb_check.c" '' }
        Add-Dir "$R\src\win"
    }
    $defs = @('HLE_BUILD_NUM=21')
    if ($Target -eq 'vita') { $defs += 'VITA_DATA_DIR="ux0:data/scarfacewiy"' }                     # uma pasta so: dados, logs e jogos salvos
    if (One PACK_NATIVES) { $defs += 'HLE_YNATIVE' }
    $defs += @($V.PACK_DEFINES) + $Defines
    if ($Audio) {
        if (-not @($V.PACK_AUDIO_SOURCES).Count) { throw 'FALHOU: -Audio: o pack nao tem [build] audio_sources' }
        Add-Dir "$core\audio"
        foreach ($d in @($V.PACK_AUDIO_SOURCES)) { Add-Dir $d }
        $defs += 'HLE_HAVE_AUDIO_MODEL'
    }
    $made = @('hle_bind.h', 'hle_bind.c', 'hle_pack.h')
    $iop = @($V.PACK_IOP_MODULES)
    if ($iop.Count) {
        foreach ($f in 'iop_rt.c', 'iop_rt_libs.c', 'iop_rt.h', 'iop_rt_int.h') { Add-File "$core\ps2rc\iop\rt\$f" '' }
        $ext = ''; $tab = ''
        foreach ($m in $iop) {
            $k, $p = $m.Split('=', 2)
            if (-not [IO.File]::Exists($p)) { throw "FALHOU: iop_modules: falta $p (tools\Convert-Iop.ps1)" }
            Add-File $p ''
            $sym = [IO.Path]::GetFileNameWithoutExtension($p)
            $ext += "extern const IopModule $sym;`n"
            $tab += "    { `"$k`", &$sym },`n"
        }
        Write-IfChanged "$B\hle\hle_iop_modules.c" ("/* gerado por tools/Build-Ps2rc.ps1 a partir de [build] iop_modules */`n#include `"hle_iop_rt.h`"`n$ext" +
            "const HleIopModuleEntry hle_iop_modules[] = {`n$tab    { 0, 0 }`n};`n")
        $made += 'hle_iop_modules.c'
        $defs += 'HLE_HAVE_IOP_RT'
    }
    foreach ($e in @($V.PACK_EMBED)) {
        $k, $p = $e.Split('=', 2)
        [void](Run "embed $e" $py @('-B', '-X', 'utf8', "$core\mk\embed_c.py", $p, $k, "$B\hle\embed_$k.c") $B)
        $made += "embed_$k.c"
    }
    foreach ($f in Get-ChildItem "$B\hle" -File) {           # fontes que sairam da lista
        if (-not $files.ContainsKey($f.Name) -and $made -notcontains $f.Name) { Remove-Item -Confirm:$false $f.FullName }
    }
    foreach ($f in $files.GetEnumerator()) { Copy-IfChanged $f.Value "$B\hle\$($f.Key)" }

    $tn = "$($V.TRANS_NAME),alias=$alias,layout=$(if ($layout) { Split-Path $layout -Leaf } else { 'none' })"
    if ($yHdr) { $tn += ',y=' + $yHdr.Replace(',', '+') }
    $defs += "HLE_TRANSLATION=`"$tn`""
    Say (Run 'bind.py (nomes dos ganchos)' $py @('-B', '-X', 'utf8', "$core\ps2rc\bind.py", $hooks, "$B\hle\hle_bind.h", "$B\hle") $B).Trim()
    [void](Run 'hle_pack.h' $py @('-B', '-X', 'utf8', "$core\ps2rc\pack.py", 'cheader', $Pack, "$B\hle\hle_pack.h") $B)
    $ph = @("$core\ps2rc\pipeline\patch_rt_header.py", "$core\runtime\r5900_rt.h", "$B\hle\rt\r5900_rt.h", '--mode', $(if ($Target -eq 'pc') { 'check' } else { 'psp' }), '--alias', $alias)
    if ($maskbase) { $ph += '--maskbase' }
    $yh = @($yHdr.Split(',') | Where-Object { $_ -and $_ -cnotmatch '^ca2?$' }) -join ','     # ca / ca2: so do PSP
    if ($yh) { $ph += '--y', $yh }
    [void](Run 'patch_rt_header' $py (@('-B', '-X', 'utf8') + $ph) $B)
    if ($Beside) {
        [void](Run 'mark_stores' $py @('-B', '-X', 'utf8', "$R\tools\mark_stores.py", 'header', "$B\hle\rt\r5900_rt.h") $B)
        $defs += 'SCAR_BESIDE'
    }

    # ------------------------------------------------------------ 4. compilacao
    $split = { param($s) @($s -split '\s+' | Where-Object { $_ }) }
    if ($Target -eq 'pc') {
        $cc = "$pcBin\gcc.exe"
        $fp = '-frounding-math', '-ffp-contract=off', '-fno-fast-math', '-fno-strict-aliasing'
        # x64 do Windows: enderecos fixos abaixo de 2 GB, senao um simbolo fraco ausente nao vale NULL (a ligacao falha);
        # disposicao de campos de bits como no Linux; off_t de 64 bits
        $win = '-mcmodel=small', '-mno-ms-bitfields', '-D_FILE_OFFSET_BITS=64', '-D__USE_MINGW_ANSI_STDIO=1', "-I$(Fwd $R)/src/win/include"
        $genArgs = @('-O1') + $(if ($maskbase) { '-DRMB_CHECK' }) + @('-std=gnu11', '-w') + $fp + $win + @('-Ihle/rt', '-Igen') + (& $split (One PACK_Y_GEN))
        $hleArgs = @('-O2', '-g', '-std=gnu11', '-Wall', '-Wno-unused-function', '-Wno-unused-variable', '-Wno-format-truncation') + $fp + $win + @('-Ihle/rt', '-Ihle', '-Igen')
        $asmArgs = @(); $pcLd = @()
        if ($Lto) { $x = '--param=max-inline-insns-single=160', '--param=inline-min-speedup=8'; $genArgs += @('-flto', '-fno-fat-lto-objects') + $x; $pcLd = @("-flto=$Jobs", '-O1') + $x }
    } else {
        $cc = "$sdk\bin\arm-vita-eabi-gcc.exe"
        $arch = '-mcpu=cortex-a9', '-mfpu=neon', '-mthumb'
        $fp = '-fno-fast-math', '-fno-math-errno', '-frounding-math', '-ffp-contract=off', '-fno-strict-aliasing'
        $repro = @(foreach ($m in @((Fwd $B), '.'), @((Fwd $sdk), '/vitasdk'), @((Fwd $R), '/src')) { "-fdebug-prefix-map=$($m[0])=$($m[1])"; "-fmacro-prefix-map=$($m[0])=$($m[1])" })
        $genArgs = @('-O2') + $arch + @('-std=gnu11', '-w') + $fp + $repro + @('-Ihle/rt', '-Igen') + (& $split (One PACK_Y_GEN))
        # sem mudar a ordem das contas antes de escolher os registradores: com tantas variaveis por funcao, isso enchia a pilha (7 % menos instrucoes, 30 % menos idas a ela)
        if ($Branches) { $genArgs += '-fno-schedule-insns' }
        # -fno-reorder-functions: os nomes das secoes ficam os de order.ld
        if ($PgoRecord) { $genArgs += '-fprofile-generate', '-fprofile-update=single', '-fprofile-info-section=gcov_info', '-fno-profile-values', '-fno-profile-reorder-functions', '-fno-reorder-functions' }
        if ($PgoUse) {
            $bins = @(Get-ChildItem (Full $PgoUse) | Where-Object { $_.Name -like '*.bin' } | ForEach-Object { $_.FullName }); if (-not $bins.Count) { throw "FALHOU: -PgoUse: nenhum .bin em $PgoUse" }
            Say (Run 'unpack_pgo' $py (@('-B', '-X', 'utf8', "$R\tools\unpack_pgo.py", "$B\obj\gen") + $bins) $B).Trim()
            # -fprofile-partial-training: o que a partida gravada nao visitou fica em -O2 normal; sem isso o GCC o encolhe, e outra missao sairia mais lenta
            $genArgs += '-fprofile-use', '-fprofile-partial-training', '-fprofile-correction', '-Wno-missing-profile', '-fno-reorder-functions', "-DSCAR_PERFIL=$((Hash-Text (@($bins | ForEach-Object { Hash-File $_ }) -join ' ')).Substring(0, 8))"
        }
        # as funcoes de cada quadro juntas na memoria (tools\make_order.py), e as pequenas dentro de quem as chama (-Lto)
        $order = "$OrderDir\order.ld"; $layoutLd = @()
        if (Test-Path $order) { Copy-Item $order "$B\order.ld" -Force; $genArgs += '-ffunction-sections'; $layoutLd += '-Wl,--section-ordering-file=order.ld' }
        if ($Lto) { $inlP = '--param=max-inline-insns-single=160', '--param=inline-min-speedup=8'; $genArgs += @('-flto', '-fno-fat-lto-objects') + $inlP; $layoutLd += @("-flto=$Jobs", '-O2', '-ffunction-sections') + $inlP; $env:PATH = "$R\toolchain\w64devkit\bin;$env:PATH" }
        $hleArgs = @('-O2', '-g') + $arch + @('-std=gnu11', '-DHLE_VITA', '-Wall', '-Wno-unused-function', '-Wno-unused-variable', '-Wno-format', '-Wno-format-truncation') + $fp + $repro + @('-Ihle/rt', '-Ihle', '-Igen')
        $asmArgs = $arch
    }
    if ($Tags) { $hleArgs += '-DSCAR_TAGS' }
    $hleArgs += @($defs | Where-Object { $_ } | ForEach-Object { "-D$_" })
    $ccId = "$cc $(Stamp $cc)"
    $watched = @(foreach ($d in 'gen', 'hle', 'hle\rt') { Get-ChildItem "$B\$d" -File | Where-Object { $_.Extension -cin '.h', '.def' } | ForEach-Object { "$($d.Replace('\', '/'))/$($_.Name)" } })
    $headerNames = @($watched | Where-Object { $_ -notlike 'hle/*' -or $_ -like 'hle/rt/*' }) -join ' '
    $ee = & $split $GenEe
    $gen = @(foreach ($f in Get-ChildItem "$B\gen" -File | Sort-Object Length -Descending) {
        if ($f.Extension -ceq '.c') { Unit "gen/$($f.Name)" "obj/gen/$($f.BaseName).o" $(if ($f.Name -cmatch '^(main|ov\d+)_') { $genArgs + $ee } else { $genArgs }) }
    })
    $headerNames = $watched -join ' '                        # um cabecalho novo tambem refaz os objetos do HLE
    $srcs = @(Get-ChildItem "$B\hle" -File | Where-Object { $_.Extension -cin '.c', '.S' } | Sort-Object Name)

    # identificacao da montagem do Vita: hora + conteudo do nucleo ajustado, das fontes e da traducao
    if ($Target -eq 'vita') {
        $h = @($sigHash, $ccId, ($genArgs -join ' '), ($ee -join ' '), ($hleArgs -join ' '), (@($V.PACK_VITA_LDFLAGS) -join ' '), [string]$V.VITA_TITLEID, (One PACK_TITLE))
        foreach ($f in Get-ChildItem "$B\hle" -File -Recurse | Sort-Object FullName) { $h += "$($f.Name) $(Hash-File $f.FullName)" }
        $content = (Hash-Text ($h -join "`n")).Substring(0, 8)
        if (-not $BuildId) {
            $prev = if ((Test-Path "$B\build_id.txt") -and (Test-Path "$B\ps2rc.vpk")) { [IO.File]::ReadAllText("$B\build_id.txt").Trim() } else { '' }
            $BuildId = if ($prev -clike "*_$content") { $prev } else { "$(Get-Date -Format 'MMdd-HHmm')_$content" }
        }
        if ($BuildId -match '[\s"\\]') { throw 'FALHOU: -BuildId nao pode ter espacos, aspas nem barras invertidas' }
    }
    $hle = @(foreach ($f in $srcs) {
        if ($f.Extension -ceq '.S') { $a = $asmArgs }
        else {
            $a = $hleArgs
            if ($Target -eq 'vita' -and [IO.File]::ReadAllText($f.FullName).Contains('HLE_BUILD_ID')) { $a = $a + "-DHLE_BUILD_ID=`"$BuildId`"" }
        }
        Unit "hle/$($f.Name)" "obj/hle/$($f.BaseName).o" $a
    })
    $dup = @($srcs | Group-Object BaseName | Where-Object { $_.Count -gt 1 })
    if ($dup.Count) { throw "FALHOU: .c e .S com o mesmo nome: $(@($dup | ForEach-Object { $_.Name }) -join ', ')" }

    $watchedAll = $watched
    $watched = @($watchedAll | Where-Object { $_ -like 'gen/*' -or $_ -like 'hle/rt/*' })
    Say "compilando com $Jobs processos: $($gen.Count) unidades convertidas, $($hle.Count) do HLE"
    # o HLE primeiro: e curto, e um erro nele aparece antes da parte demorada
    $watched = $watchedAll
    $n2 = Compile $cc $hle
    $watched = @($watchedAll | Where-Object { $_ -like 'gen/*' -or $_ -like 'hle/rt/*' })
    $n1 = Compile $cc $gen
    Say "compilados: $n1 de $($gen.Count) convertidas, $n2 de $($hle.Count) do HLE"
    $units = $gen + $hle
    foreach ($d in 'gen', 'hle') {                           # objetos de fontes que nao existem mais
        $names = @{}
        foreach ($u in $units) { $names[$u.Obj] = 1 }
        foreach ($f in Get-ChildItem "$B\obj\$d\*.o") { if (-not $names["obj/$d/$($f.Name)"]) { Remove-Item -Confirm:$false "$B\obj\$d\$($f.BaseName).o*" } }
    }

    # ------------------------------------------------------------ 5. ligacao
    Write-Rsp "$B\objs.rsp" @($units | ForEach-Object { $_.Obj })
    $objStamp = Hash-Text (@($units | ForEach-Object { "$($_.Obj) $(Stamp "$B\$($_.Obj)")" }) -join "`n")
    if ($Target -eq 'pc') {
        $ld = @('-o', 'ps2rc_host.exe', '@objs.rsp', '-mcmodel=small', '-Wl,--image-base=0x400000', '-Wl,--disable-dynamicbase', '-static') + $pcLd + @($V.PACK_HOST_LDFLAGS) + @('-lm')
        $key = Hash-Text "$ccId $ld $objStamp"
        $exe = "$B\ps2rc_host.exe"
        if (-not (Test-Path $exe) -or -not (Test-Path "$B\link.key") -or [IO.File]::ReadAllText("$B\link.key") -cne $key) {
            if (Test-Path $exe) { Remove-Item -Confirm:$false $exe }
            [void](Run 'ligacao de ps2rc_host.exe' (Fwd $cc) $ld $B)
            [IO.File]::WriteAllText("$B\link.key", $key)
        } else { Say 'ligacao: sem mudancas' }
        Say "pronto: $exe ($([math]::Round((Get-Item $exe).Length / 1MB, 1)) MB)"
    } else {
        $title = [string]$V.VITA_TITLEID; if ($Tags) { $title = $title.Substring(0, 8) + ([int][string]$title[8] + 1) % 10 }     # um icone so dele
        if ($PgoRecord) { $title = $title.Substring(0, 8) + '9' }
        if ($title -cnotmatch '^[A-Z]{4}\d{5}$') { throw "FALHOU: [id] vita_titleid '$title' (4 letras maiusculas e 5 numeros)" }
        $name = "$($BuildId.Split('_')[0]) $(if (One PACK_TITLE) { One PACK_TITLE } else { 'PS2RC' })$(if ($Tags) { ' MEDIDOR' })"
        $wrap = '-Wl,--wrap=malloc,--wrap=calloc,--wrap=realloc,--wrap=memalign,--wrap=free,--wrap=abort', '-Wl,--wrap=sceKernelAllocMemBlock,--wrap=sceKernelFreeMemBlock'
        $libs = & $split ('-lvitashark -lSceShaccCgExt -ltaihen_stub -lSceShaccCg_stub -lSceGxm_stub -lSceSysmodule_stub -lSceAppMgr_stub -lSceDisplay_stub ' +
            '-lSceCtrl_stub -lSceTouch_stub -lSceMotion_stub -lScePower_stub -lSceSysmem_stub -lSceIofilemgr_stub -lSceLibKernel_stub -lSceKernelThreadMgr_stub -lSceNet_stub ' +
            '-lSceNetCtl_stub -lSceRtc_stub -lSceAudio_stub -lz -lm -lstdc++ -lgcov')
        $tail = @($V.PACK_VITA_LDFLAGS) + $libs
        $ld = $arch + @('-Wl,-q') + $layoutLd + $wrap; if (Test-Path $order) { $objStamp += Hash-File $order }
        $key = Hash-Text "$ccId $ld $tail $objStamp $title $name"
        $vpk = "$B\ps2rc.vpk"
        if (-not (Test-Path $vpk) -or -not (Test-Path "$B\link.key") -or [IO.File]::ReadAllText("$B\link.key") -cne $key) {
            foreach ($f in 'ps2rc.elf', 'ps2rc.velf', 'eboot.bin', 'param.sfo', 'ps2rc.vpk', 'link.key') { if (Test-Path "$B\$f") { Remove-Item -Confirm:$false "$B\$f" } }
            $pad = @()
            if ($Lto) {                                          # religar demora minutos: a folga ja na primeira vez
                [IO.File]::WriteAllText("$B\obj\vita_pad.S", "`t.section .text.zz_vita_pad,`"ax`"`n`t.globl ps2rc_vita_pad`nps2rc_vita_pad:`n`t.space 12288`n")
                [void](Run 'vita_pad.S' $cc ($arch + @('-c', 'obj/vita_pad.S', '-o', 'obj/vita_pad.o')) $B)
                $pad = '-Wl,-u,ps2rc_vita_pad', 'obj/vita_pad.o'
            }
            [void](Run 'ligacao de ps2rc.elf' (Fwd $cc) ($ld + @('-o', 'ps2rc.elf', '@objs.rsp') + $pad + $tail) $B)
            # vita-elf-create poe os dados dele no fim do codigo: com menos de 8 KB livres antes dos dados, liga de novo com folga
            $seg = @((Run 'readelf' "$sdk\bin\arm-vita-eabi-readelf.exe" @('-lW', 'ps2rc.elf') $B) -split "`n" | Where-Object { $_ -match '^\s*LOAD\s' } | ForEach-Object { , ($_.Trim() -split '\s+') })
            if ($seg.Count -lt 2) { throw "FALHOU: ps2rc.elf tem $($seg.Count) segmentos LOAD (2 esperados)" }
            $gap = [Convert]::ToInt64($seg[1][2], 16) - [Convert]::ToInt64($seg[0][2], 16) - [Convert]::ToInt64($seg[0][4], 16)
            if ($gap -lt 8192) {
                Say "o codigo termina $gap bytes antes dos dados: ligando de novo com folga"
                [IO.File]::WriteAllText("$B\obj\vita_pad.S", "`t.section .text.zz_vita_pad,`"ax`"`n`t.globl ps2rc_vita_pad`nps2rc_vita_pad:`n`t.space 8192`n")
                [void](Run 'vita_pad.S' $cc ($arch + @('-c', 'obj/vita_pad.S', '-o', 'obj/vita_pad.o')) $B)
                [void](Run 'ligacao de ps2rc.elf com folga' (Fwd $cc) ($ld + @('-Wl,-u,ps2rc_vita_pad', '-o', 'ps2rc.elf', '@objs.rsp', 'obj/vita_pad.o') + $tail) $B)
            }
            foreach ($s in @(@('vita-elf-create', 'ps2rc.velf', @('ps2rc.elf', 'ps2rc.velf')), @('vita-make-fself', 'eboot.bin', @('-s', 'ps2rc.velf', 'eboot.bin')),
                    @('vita-mksfoex', 'param.sfo', @('-s', "TITLE_ID=$title", $name, 'param.sfo')), @('vita-pack-vpk', 'ps2rc.vpk', @('-s', 'param.sfo', '-b', 'eboot.bin', 'ps2rc.vpk')))) {
                $o = Run $s[0] "$sdk\bin\$($s[0]).exe" $s[2] $B
                if (-not (Test-Path "$B\$($s[1])")) { Stop-WithOutput "$($s[0]) nao criou $($s[1])" $o }
            }
            [IO.File]::WriteAllText("$B\build_id.txt", $BuildId)
            [IO.File]::WriteAllText("$B\link.key", $key)
        } else { Say 'ligacao: sem mudancas' }
        Say (Run 'size' "$sdk\bin\arm-vita-eabi-size.exe" @('ps2rc.elf') $B).Trim()
        Say "pronto: $vpk ($([math]::Round((Get-Item $vpk).Length / 1MB, 2)) MB), id $BuildId, titulo $title"
    }
} catch {
    Write-Host $_.Exception.Message -ForegroundColor Red
    if ($_.Exception.Message -notlike 'FALHOU*') { Write-Host $_.ScriptStackTrace }
    exit 1
} finally {
    if ($lock) { $lock.Dispose() }
}
exit 0
