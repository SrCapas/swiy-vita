<#
.SYNOPSIS
  Monta um ELF de PS2 proprio, so com rotinas de teste escritas aqui, e o converte com o ps2_recomp.
.DESCRIPTION
  Nao usa nada do jogo. Saida em build\bench\{bench.elf,functions.csv,bench.toml,generated}.
#>
$ErrorActionPreference = 'Stop'
$root = Split-Path $PSScriptRoot -Parent
$out = "$root\build\bench"; $null = New-Item -ItemType Directory -Force $out
$base = 0x00100000
$code = New-Object 'Collections.Generic.List[uint32]'
$funcs = New-Object 'Collections.Generic.List[object]'

function Add-W([int64]$w) { $code.Add([uint32]($w -band 0xFFFFFFFFL)) }
function Add-I($op, $rs, $rt, $imm) { Add-W (([int64]$op -shl 26) -bor ($rs -shl 21) -bor ($rt -shl 16) -bor ($imm -band 0xFFFF)) }
function Add-R($fn, $rs, $rt, $rd, $sa = 0) { Add-W (($rs -shl 21) -bor ($rt -shl 16) -bor ($rd -shl 11) -bor ($sa -shl 6) -bor $fn) }
function Add-F($fn, $ft, $fs, $fd) { Add-W ((0x11L -shl 26) -bor (16 -shl 21) -bor ($ft -shl 16) -bor ($fs -shl 11) -bor ($fd -shl 6) -bor $fn) }
function Get-Pc { $base + 4 * $code.Count }
function Add-Bne($rs, $rt, $target) { Add-I 5 $rs $rt ((($target - (Get-Pc) - 4) / 4)) }
function Add-Jal($target) { Add-W ((3L -shl 26) -bor ($target -shr 2)) }
function Start-Fn($name) { $script:fnName = $name; $script:fnStart = Get-Pc }
function Stop-Fn { $funcs.Add([pscustomobject]@{ n = $fnName; s = $fnStart; e = (Get-Pc) }); while ($code.Count % 4) { Add-W 0 } }
# opcodes
$ADDIU = 9; $LW = 35; $SW = 43; $LBU = 36; $LWC1 = 49; $SWC1 = 57; $LQ = 30; $SQ = 31; $LD = 55; $SD = 63
$ADDU = 0x21; $DADDU = 0x2D; $XOR = 0x26; $SLL = 0; $SRL = 2; $JR = 8; $JALR = 9
$FADD = 0; $FMUL = 2; $FMADD = 0x1C; $FMULA = 0x1A; $FMADDA = 0x1E

# 1) inteiros e memoria: 12 instrucoes por volta. a0=origem a1=destino a2=quantidade -> v0
Start-Fn 'bench_int'
Add-R $DADDU 0 0 2
$l = Get-Pc
Add-I $LW 4 8 0; Add-I $ADDIU 4 4 4; Add-R $SLL 0 8 9 5; Add-R $SRL 0 8 10 3
Add-R $XOR 9 10 9; Add-R $ADDU 2 9 2; Add-I $LW 5 11 0; Add-R $ADDU 11 2 11; Add-I $SW 5 11 0
Add-I $ADDIU 6 6 -1; Add-Bne 6 0 $l; Add-I $ADDIU 5 5 4
Add-R $JR 31 0 0; Add-W 0
Stop-Fn

# 2) ponto flutuante: 22 instrucoes por vertice. a0=matriz 3x4 a1=origem a2=destino a3=quantidade
Start-Fn 'bench_float'
for ($k = 0; $k -lt 12; $k++) { Add-I $LWC1 4 $k (4 * $k) }
$l = Get-Pc
for ($k = 0; $k -lt 3; $k++) { Add-I $LWC1 5 (12 + $k) (4 * $k) }
for ($k = 0; $k -lt 3; $k++) {
    Add-F $FMULA 12 (4 * $k) 0; Add-F $FMADDA 13 (4 * $k + 1) 0
    Add-F $FMADD 14 (4 * $k + 2) (15 + $k); Add-F $FADD (4 * $k + 3) (15 + $k) (15 + $k)
}
for ($k = 0; $k -lt 3; $k++) { Add-I $SWC1 6 (15 + $k) (4 * $k) }
Add-I $ADDIU 5 5 16; Add-I $ADDIU 7 7 -1; Add-Bne 7 0 $l; Add-I $ADDIU 6 6 16
Add-R $JR 31 0 0; Add-W 0
Stop-Fn

# 3) copia de blocos de 128 bits: 8 instrucoes por 32 bytes. a0=origem a1=destino a2=voltas
Start-Fn 'bench_copy'
$l = Get-Pc
Add-I $LQ 4 8 0; Add-I $LQ 4 9 16; Add-I $SQ 5 8 0; Add-I $SQ 5 9 16
Add-I $ADDIU 4 4 32; Add-I $ADDIU 6 6 -1; Add-Bne 6 0 $l; Add-I $ADDIU 5 5 32
Add-R $JR 31 0 0; Add-W 0
Stop-Fn

# 4) chamadas curtas: 15 instrucoes por chamada (9 na folha, 6 no laco)
Start-Fn 'bench_leaf'
$leaf = Get-Pc
Add-I $ADDIU 29 29 -16; Add-I $SD 29 31 0; Add-I $LW 4 2 0; Add-I $LW 4 3 4; Add-R $ADDU 2 3 2
Add-I $SW 4 2 4; Add-I $LD 29 31 0; Add-R $JR 31 0 0; Add-I $ADDIU 29 29 16
Stop-Fn
Start-Fn 'bench_calls'   # a0=objeto a1=quantidade -> v0
Add-I $ADDIU 29 29 -64; Add-I $SD 29 31 0; Add-I $SQ 29 16 16; Add-I $SQ 29 17 32; Add-I $SQ 29 18 48
Add-R $DADDU 4 0 16; Add-R $DADDU 5 0 17; Add-R $DADDU 0 0 18
$l = Get-Pc
Add-Jal $leaf; Add-R $DADDU 16 0 4; Add-R $ADDU 18 2 18; Add-I $ADDIU 17 17 -1; Add-Bne 17 0 $l; Add-W 0
Add-R $DADDU 18 0 2
Add-I $LD 29 31 0; Add-I $LQ 29 16 16; Add-I $LQ 29 17 32; Add-I $LQ 29 18 48; Add-R $JR 31 0 0; Add-I $ADDIU 29 29 64
Stop-Fn

# 5) codigo espalhado: 512 funcoes diferentes de 71 instrucoes, chamadas por ponteiro (78 com o laco)
Start-Fn 'bench_spread'  # a0=objeto a1=tabela de ponteiros a2=quantidade -> v0
Add-I $ADDIU 29 29 -80; Add-I $SD 29 31 0; for ($k = 0; $k -lt 4; $k++) { Add-I $SQ 29 (16 + $k) (16 + 16 * $k) }
Add-R $DADDU 4 0 16; Add-R $DADDU 5 0 17; Add-R $DADDU 6 0 18; Add-R $DADDU 0 0 19
$l = Get-Pc
Add-I $LW 17 25 0; Add-R $JALR 25 0 31; Add-R $DADDU 16 0 4; Add-R $ADDU 19 2 19
Add-I $ADDIU 18 18 -1; Add-Bne 18 0 $l; Add-I $ADDIU 17 17 4
Add-R $DADDU 19 0 2
Add-I $LD 29 31 0; for ($k = 0; $k -lt 4; $k++) { Add-I $LQ 29 (16 + $k) (16 + 16 * $k) }
Add-R $JR 31 0 0; Add-I $ADDIU 29 29 80
Stop-Fn
$spread = @()
for ($k = 0; $k -lt 512; $k++) {
    Start-Fn ('bench_f{0:d3}' -f $k); $spread += Get-Pc
    Add-I $ADDIU 29 29 -16; Add-I $SD 29 31 0; Add-R $DADDU 0 0 2
    for ($b = 0; $b -lt 5; $b++) {
        $i = (($k * 7 + $b * 3) -band 63) * 8; $f = 0x400 + (($k + $b) -band 31) * 8; $o = 0x800 + (($k * 3 + $b) -band 63) * 4
        Add-I $LW 4 8 $i; Add-I $ADDIU 8 8 ($k + 1); Add-R $SLL 0 8 9 2; Add-R $ADDU 9 8 10; Add-I $SW 4 10 ($i + 4)
        Add-I $LWC1 4 0 $f; Add-I $LWC1 4 1 ($f + 4); Add-F $FMUL 1 0 2; Add-F $FADD 0 2 3; Add-I $SWC1 4 3 $o
        Add-I $LBU 4 11 $i; Add-I 4 11 0 1; Add-R $ADDU 2 10 2
    }
    Add-I $LD 29 31 0; Add-R $JR 31 0 0; Add-I $ADDIU 29 29 16
    Stop-Fn
}

# ELF32 MIPS little-endian: cabecalho, um segmento, secoes .text e .shstrtab
$text = New-Object byte[] (4 * $code.Count); [Buffer]::BlockCopy($code.ToArray(), 0, $text, 0, $text.Length)
$str = [Text.Encoding]::ASCII.GetBytes("`0.text`0.shstrtab`0")
$ms = New-Object IO.MemoryStream; $w = New-Object IO.BinaryWriter $ms
$offText = 0x1000; $offStr = $offText + $text.Length; $offSh = ($offStr + $str.Length + 15) -band -16
$w.Write([byte[]](0x7F, 0x45, 0x4C, 0x46, 1, 1, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0)); $w.Write([uint16]2); $w.Write([uint16]8)
foreach ($v in 1, $base, 52, $offSh, 0x20924000) { $w.Write([uint32]$v) }
foreach ($v in 52, 32, 1, 40, 3, 2) { $w.Write([uint16]$v) }
foreach ($v in 1, $offText, $base, $base, $text.Length, $text.Length, 5, 0x1000) { $w.Write([uint32]$v) }
$w.Seek($offText, 0) | Out-Null; $w.Write($text); $w.Write($str); $w.Seek($offSh, 0) | Out-Null
foreach ($v in (@(0) * 10) + @(1, 1, 6, $base, $offText, $text.Length, 0, 0, 16, 0) + @(7, 3, 0, 0, $offStr, $str.Length, 0, 0, 1, 0)) { $w.Write([uint32]$v) }
$w.Flush(); [IO.File]::WriteAllBytes("$out\bench.elf", $ms.ToArray())

@('Name,Start,End,Size') + @($funcs | ForEach-Object { '{0},0x{1:X8},0x{2:X8},{3}' -f $_.n, $_.s, $_.e, ($_.e - $_.s) }) | Out-File "$out\functions.csv" -Encoding ascii
$u = $out -replace '\\', '/'
@('[general]', "input = `"$u/bench.elf`"", "output = `"$u/generated`"", "ghidra_output = `"$u/functions.csv`"", 'single_file_output = false',
  'low_memory_mode = true', 'output_worker_threads = 2', 'patch_syscalls = false', 'patch_cop0 = true', 'patch_cache = true',
  'stubs = []', 'entry_points = []', 'skip = []') | Out-File "$out\bench.toml" -Encoding ascii
$h = @('#pragma once', '#include <cstdint>')
foreach ($f in $funcs | Select-Object -First 6) { $h += "constexpr uint32_t PC_$($f.n) = 0x{0:X}u;" -f $f.s }
$h += 'constexpr uint32_t kSpread[512] = {' + (($spread | ForEach-Object { '0x{0:X}u' -f $_ }) -join ',') + '};'
$h | Out-File "$out\bench_addrs.h" -Encoding ascii

if (Test-Path "$out\generated") { Remove-Item "$out\generated" -Recurse -Force }
$log = "$out\recomp.log"
cmd /c "`"$root\build\ps2recomp-win\ps2xRecomp\ps2_recomp.exe`" `"$out\bench.toml`" > `"$log`" 2>&1"
"ps2_recomp codigo=$LASTEXITCODE | instrucoes: $($code.Count) | funcoes: $($funcs.Count)"
Select-String $log -Pattern 'Functions processed|unhandled|error' | Select-Object -First 5 | ForEach-Object { $_.Line }
