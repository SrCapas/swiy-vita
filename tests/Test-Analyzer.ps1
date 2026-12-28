# Testa o analisador com um ELF sintetico, sem nenhum dado de jogo.
$ErrorActionPreference = 'Stop'
$tool = Join-Path (Split-Path $PSScriptRoot -Parent) 'tools\Analyze-Ps2Elf.ps1'
$tmp = Join-Path $env:TEMP ('ps2elf_' + [guid]::NewGuid().ToString('N'))
$null = New-Item -ItemType Directory $tmp

function New-TestElf([string]$File, [bool]$WithSections) {
    $ms = New-Object IO.MemoryStream
    $w = New-Object IO.BinaryWriter($ms)
    function Add-U32([uint32[]]$v) { foreach ($x in $v) { $w.Write($x) } }
    function Add-U16([uint16[]]$v) { foreach ($x in $v) { $w.Write($x) } }
    $shNum = if ($WithSections) { 5 } else { 0 }
    $shOff = if ($WithSections) { 0x200 } else { 0 }
    $shStr = if ($WithSections) { 4 } else { 0 }
    $w.Write([byte[]](0x7F, 0x45, 0x4C, 0x46, 1, 1, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0))
    Add-U16 2, 8
    Add-U32 1, 0x100000, 52, $shOff, 0x20924001
    Add-U16 52, 32, 1, 40, $shNum, $shStr
    Add-U32 1, 0x100, 0x100000, 0x100000, 0x20, 0x20, 5, 16
    # main: jal 0x100018 / nop / v1=64 / syscall / jr ra / nop ; helper: jr ra / nop
    $ms.Position = 0x100
    Add-U32 0x0C040006, 0, 0x24030040, 0x0000000C, 0x03E00008, 0, 0x03E00008, 0
    $ms.Position = 0x120
    Add-U32 0, 0, 0, 0, 1, 0x100000, 0x18
    $w.Write([byte[]](0x12, 0, 1, 0))
    $ms.Position = 0x140; $w.Write([Text.Encoding]::ASCII.GetBytes("`0test_main`0"))
    $ms.Position = 0x150; $w.Write([Text.Encoding]::ASCII.GetBytes("`0.text`0.symtab`0.strtab`0.shstrtab`0"))
    $ms.Position = 0x180; $w.Write([Text.Encoding]::ASCII.GetBytes("PsIIlibtest`0"))
    if ($WithSections) {
        $ms.Position = 0x200
        Add-U32 0, 0, 0, 0, 0, 0, 0, 0, 0, 0
        Add-U32 1, 1, 6, 0x100000, 0x100, 0x20, 0, 0, 4, 0
        Add-U32 7, 2, 0, 0, 0x120, 0x20, 3, 1, 4, 16
        Add-U32 15, 3, 0, 0, 0x140, 11, 0, 0, 1, 0
        Add-U32 23, 3, 0, 0, 0x150, 33, 0, 0, 1, 0
    }
    $w.Flush(); [IO.File]::WriteAllBytes($File, $ms.ToArray())
}
function Assert-True([bool]$Ok, [string]$What) {
    if (-not $Ok) { throw "FALHOU: $What" }
    "ok - $What"
}

try {
    # 1) Com simbolos, localizado pelo SYSTEM.CNF
    New-TestElf (Join-Path $tmp 'TEST_000.01') $true
    'BOOT2 = cdrom0:\TEST_000.01;1' | Out-File (Join-Path $tmp 'SYSTEM.CNF') -Encoding ascii
    $o1 = Join-Path $tmp 'out1'
    $null = & $tool -Path $tmp -OutDir $o1
    $f = @(Import-Csv (Join-Path $o1 'functions.csv')); $s = @(Import-Csv (Join-Path $o1 'syscalls.csv'))
    $md = Get-Content (Join-Path $o1 'report.md') -Raw
    Assert-True ($f.Count -eq 2) 'encontra 2 funcoes'
    Assert-True ($f[0].Name -eq 'test_main' -and $f[0].Source -eq 'symbol') 'le o nome do simbolo'
    Assert-True ($f[1].Address -eq '0x00100018' -and $f[1].Source -eq 'jal') 'resolve o alvo do jal'
    Assert-True ($s.Count -eq 1 -and $s[0].Name -eq 'CreateSema') 'identifica a syscall'
    Assert-True ($md.Contains('PsIIlibtest')) 'encontra pista de biblioteca'
    Assert-True ($md.Contains('(jr ra): 2')) 'conta os retornos'

    # 2) Sem secoes nem simbolos
    $e2 = Join-Path $tmp 'STRIPPED.ELF'; $o2 = Join-Path $tmp 'out2'
    New-TestElf $e2 $false
    $null = & $tool -Path $e2 -OutDir $o2
    Assert-True ((Get-Content (Join-Path $o2 'report.md') -Raw).Contains('NAO: executavel sem simbolos')) 'detecta ausencia de simbolos'
    Assert-True (@(Import-Csv (Join-Path $o2 'functions.csv')).Count -eq 2) 'usa os segmentos quando nao ha secoes'

    # 3) Entradas invalidas
    $bad = Join-Path $tmp 'bad.bin'; [IO.File]::WriteAllBytes($bad, (New-Object byte[] 100))
    $msg = ''; try { $null = & $tool -Path $bad -OutDir $o2 } catch { $msg = "$_" }
    Assert-True ($msg.Contains('Nao e um arquivo ELF')) 'rejeita arquivo que nao e ELF'
    $cut = Join-Path $tmp 'cut.elf'; $b = [IO.File]::ReadAllBytes($e2); [IO.File]::WriteAllBytes($cut, $b[0..0x10F])
    $msg = ''; try { $null = & $tool -Path $cut -OutDir $o2 } catch { $msg = "$_" }
    Assert-True ($msg.Contains('passa do fim')) 'rejeita arquivo truncado'
    'Todos os testes passaram.'
} finally { Remove-Item -LiteralPath $tmp -Recurse -Force -Confirm:$false }
