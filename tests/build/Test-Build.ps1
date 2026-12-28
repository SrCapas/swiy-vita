# Test-Build.ps1 - the PS2RC example program from its assembly source to a running .exe and to a .vpk, then the incremental
# rules and the failure paths of tools\Build-Ps2rc.ps1 and tools\Try-Ps2rc.ps1. About two minutes. Uses only out\ps2rc\tests\build.
param([int]$Jobs = 4, [switch]$NoVita)
$R = Split-Path (Split-Path $PSScriptRoot)
$C = "$R\third_party\ffxii-vita-ref\PS2RC-Vita-custom"
$W = "$R\out\ps2rc\tests\build"
$py = "$R\toolchain\python\python.exe"
$P = "$W\pack"
$u = New-Object Text.UTF8Encoding $false
$script:bad = 0
function Check([string]$what, [bool]$ok, $output) {
    if ($ok) { "ok    $what" } else { $script:bad++; "FAIL  $what"; $output | Select-Object -Last 25 | ForEach-Object { "      | $_" } }
}
function Build([string]$target, [string[]]$more) {
    $script:o = @(& powershell.exe -NoProfile -ExecutionPolicy Bypass -File "$R\tools\Build-Ps2rc.ps1" -Target $target -Jobs $Jobs -Pack $P -Work $W -BuildDir "$W\build-$target" @more | ForEach-Object { "$_" })
    $script:rc = $LASTEXITCODE
}
function Try-It([string]$test, [int]$sec, [string[]]$more) {
    $script:o = @(& powershell.exe -NoProfile -ExecutionPolicy Bypass -File "$R\tools\Try-Ps2rc.ps1" -NoBuild -Seconds $sec -Pack $P -Work $W -BuildDir "$W\build-pc" -Extra $test @more | ForEach-Object { "$_" })
    $script:rc = $LASTEXITCODE
    $script:log = [IO.File]::ReadAllText("$W\runs\try\run.log")
}
function Put([string]$path, [string]$text) { [IO.File]::WriteAllText($path, $text, $u) }
function Count-Line { @($script:o | Where-Object { $_ -match 'compilados:' }) -join '' }

if (Test-Path $W) { Remove-Item -Recurse -Force $W }
[void](New-Item -ItemType Directory -Force "$P\src", "$P\core-edits")
Copy-Item "$C\games\example\hooks.def" "$P\hooks.def"
$t = [IO.File]::ReadAllText("$C\games\example\pack.toml").Replace("[build]", "[build]`nsources = [`"src`"]")
Put "$P\pack.toml" $t
Copy-Item "$PSScriptRoot\test_pack.c" "$P\src\test_pack.c"
Put "$P\src\test_pack.h" "#define TEST_VALUE 41`n"

$env:PS2RC_WORK = $W; $env:PS2RC_LOCAL = "$W\none.toml"
Build pc
Check 'no translation yet: refused' ($rc -eq 1 -and ($o -join "`n") -match 'nao ha traducao') $o
$o = @(& $py -B -X utf8 "$PSScriptRoot\make_example_elf.py" $C "$W\example")
Check 'example.S assembled' ($LASTEXITCODE -eq 0) $o
$o = @(& $py -B -X utf8 "$C\ps2rc\pipeline\translate.py" --pack $P)
Check 'translated: 9 functions, 0 stubbed' ($LASTEXITCODE -eq 0 -and ($o -join "`n") -match '9 translated, 0 stubbed') $o

Build pc
Check 'pc build' ($rc -eq 0) $o
$bind = [IO.File]::ReadAllText("$W\build-pc\hle\hle_bind.h")
Check 'hook names keep their case: Exit bound, exit not' ($bind -cmatch 'define hle_fn_Exit fn_00100f10' -and $bind -cnotmatch 'define hle_fn_exit fn_') @()
Try-It '--psp-layout' 20
Check 'run: exit 0 and the output test_example.py expects' ($rc -eq 0 -and $log.Contains('TTY: PS2RC example: hello from a PS2 program translated to C') -and
    $log.Contains('TTY: PS2RC example: state 90afa006 000006ea c069b4d7 00011242 fffff8da') -and $log.Contains('guest Exit(0)') -and
    $log.Contains('main-loop iterations (0x100E00 calls): 60') -and $log.Contains('code-region hole check: 0 words changed')) $o
Check 'pack module linked over the weak default; %zu and %llx printed right' ($log -cmatch "test pack: value 41, size \d+, 64-bit 123456789abcdef, option ''") @()
Try-It '--test crash' 20
Check 'crash: signal 11, code 6, guest function named in the chain' ($rc -eq 6 -and $log -cmatch 'HOST SIGNAL 11' -and $log -cmatch 'test_null_write\+' -and $log -cmatch '\(fn_00100[0-9a-f]+\+') ($log -split "`n")
Check 'crash: Try shows the first fatal line' (($o -join "`n") -cmatch 'primeira linha fatal: linha \d+: HOST SIGNAL 11') $o
Try-It '--test overflow' 20
Check 'stack overflow of a guest coroutine (256 MB): reported' ($rc -eq 6 -and $log -cmatch 'HOST SIGNAL 11' -and $log -cmatch 'test_recursion\+') ($log -split "`n")
Try-It '--test stuck --stuck-seconds 2' 30
Check 'guest code stuck: watchdog, code 7, chain names the loop' ($rc -eq 7 -and $log -cmatch 'WATCHDOG: guest code stuck' -and $log -cmatch 'hle_pack_frame_tick\+') ($log -split "`n")
Try-It '--test stuck --stuck-seconds 999' 2
Check 'hard time limit: killed, 124' ($rc -eq 124) $o
Try-It '--test spam' 30 @('-MaxLogMB', '20')
$mb = (Get-Item "$W\runs\try\run.log").Length / 1MB
Check "log cap 20 MB: killed, 125 (log $([math]::Round($mb)) MB)" ($rc -eq 125 -and $mb -lt 400) $o
Remove-Item "$W\runs\try\run.log"

Build pc
Check 'nothing changed: nothing compiled or linked' ($rc -eq 0 -and (Count-Line) -match 'compilados: 0 de \d+ convertidas, 0 de' -and ($o -join "`n") -match 'ligacao: sem mudancas') $o
Put "$P\src\test_pack.h" "#define TEST_VALUE 42`n"
(Get-Item "$P\src\test_pack.h").LastWriteTime = '2001-01-01'
Build pc
Check 'changed header (older date): only its user rebuilt' ($rc -eq 0 -and (Count-Line) -match 'compilados: 0 de \d+ convertidas, 1 de') $o
Try-It '--psp-layout' 20
Check 'the new header is in the program' ($log -cmatch 'test pack: value 42,') $o
Build pc @('-GenEe', '-DTEST_FLAG')
Check 'changed flag of the translated code: its 2 units rebuilt, no HLE' ($rc -eq 0 -and (Count-Line) -match 'compilados: 2 de \d+ convertidas, 0 de') $o
Build pc
Check 'flag removed: the 2 units rebuilt again' ($rc -eq 0 -and (Count-Line) -match 'compilados: 2 de \d+ convertidas, 0 de') $o
$g = "$W\example\trans\main_000.c"
$gt = [IO.File]::ReadAllText($g)
Put $g ($gt + "/* changed */`n")
Build pc
Check 'changed translation: its unit rebuilt' ($rc -eq 0 -and (Count-Line) -match 'compilados: 1 de \d+ convertidas, 0 de') $o
Put $g $gt

$json = '[{"file": "hle/core/hle_main.c", "old": "guest BREAK %u at", "new": "guest BREAK (edited) %u at", "why": "test"}]'
Put "$P\core-edits\a.json" $json
Build pc
Check 'core edit applied in the copy, 1 HLE object rebuilt' ($rc -eq 0 -and (Count-Line) -match ', 1 de \d+ do HLE' -and [IO.File]::ReadAllText("$W\build-pc\hle\hle_main.c").Contains('guest BREAK (edited) %u at')) $o
Build pc
Check 'same edit again: nothing compiled' ($rc -eq 0 -and (Count-Line) -match 'compilados: 0 de \d+ convertidas, 0 de') $o
Check 'the core itself is unchanged' (-not [IO.File]::ReadAllText("$C\hle\core\hle_main.c").Contains('(edited)')) @()
Put "$P\core-edits\a.json" $json.Replace('guest BREAK %u at', 'guest break %u at')
Build pc
Check 'core edit not found (other case): refused' ($rc -eq 1 -and ($o -join "`n") -match "a\.json ajuste 1: o texto 'old' aparece 0 vezes") $o
Put "$P\core-edits\a.json" $json.Replace('guest BREAK %u at', 'return')
Build pc
Check 'core edit found many times: refused' ($rc -eq 1 -and ($o -join "`n") -match "'old' aparece \d\d+ vezes") $o
Remove-Item "$P\core-edits\a.json"
Put "$P\src\broken.c" "int broken(void) { return missing_name; }`n"
Build pc
Check 'compile error: stops and shows it' ($rc -eq 1 -and ($o -join "`n") -match "broken\.c[\s\S]*'missing_name' undeclared") $o
Put "$P\src\broken.c" "int not_there(void); int broken(void) { return not_there(); }`n"
Build pc
Check 'link error: stops, shows it, leaves no old program' ($rc -eq 1 -and ($o -join "`n") -match "undefined reference to .not_there" -and -not (Test-Path "$W\build-pc\ps2rc_host.exe")) $o
Remove-Item "$P\src\broken.c"
Build pc
Check 'source removed: builds again' ($rc -eq 0 -and -not (Test-Path "$W\build-pc\obj\hle\broken.o")) $o

if (-not $NoVita) {
    Build vita
    Check 'vita build' ($rc -eq 0) $o
    Add-Type -AssemblyName System.IO.Compression.FileSystem
    if (Test-Path "$W\build-vita\ps2rc.vpk") {
        $z = [IO.Compression.ZipFile]::OpenRead("$W\build-vita\ps2rc.vpk")
        $names = @($z.Entries | ForEach-Object { $_.FullName }); $z.Dispose()
        $eb = [IO.File]::ReadAllBytes("$W\build-vita\eboot.bin")
        Check "vpk holds $($names -join ', '); eboot.bin is a SELF" ($names -contains 'eboot.bin' -and $names -contains 'sce_sys/param.sfo' -and [Text.Encoding]::ASCII.GetString($eb, 0, 3) -ceq 'SCE') @()
    }
    Build vita
    Check 'vita, nothing changed: nothing compiled, same vpk' ($rc -eq 0 -and (Count-Line) -match 'compilados: 0 de \d+ convertidas, 0 de' -and ($o -join "`n") -match 'ligacao: sem mudancas') $o
}
if ($script:bad) { "FAILED: $script:bad"; exit 1 }
'ALL PASSED'
