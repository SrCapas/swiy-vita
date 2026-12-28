# Testa o analisador de DOL com um arquivo sintetico, sem nenhum dado de jogo.
$ErrorActionPreference = 'Stop'
$tool = Join-Path (Split-Path $PSScriptRoot -Parent) 'tools\Analyze-WiiDol.ps1'
$tmp = Join-Path $env:TEMP ('dol_' + [guid]::NewGuid().ToString('N'))
$null = New-Item -ItemType Directory (Join-Path $tmp 'disc\sys'), (Join-Path $tmp 'disc\files')

function Assert-True([bool]$Ok, [string]$What) {
    if (-not $Ok) { throw "FALHOU: $What" }
    "ok - $What"
}
$b = New-Object byte[] 0x140
function Set-U32([int]$Off, [uint32]$Value) {
    $x = [BitConverter]::GetBytes($Value); [Array]::Reverse($x); [Array]::Copy($x, 0, $b, $Off, 4)
}

try {
    Set-U32 0x00 0x100; Set-U32 0x48 ([uint32]2147500032); Set-U32 0x90 0x20   # text0 em 0x80004000
    Set-U32 0x1C 0x120; Set-U32 0x64 ([uint32]2147504128); Set-U32 0xAC 0x20   # data0 em 0x80005000
    Set-U32 0xE0 ([uint32]2147500040)                                          # entry em 0x80004008
    # 4000: blr | 4004: nop | 4008: bl -8 | 400C: bl +12 | 4010: bctrl | 4014: ps_add | 4018: blr | 401C: nop
    $code = '4E800020', '60000000', '4BFFFFF9', '4800000D', '4E800421', '1000002A', '4E800020', '60000000'
    for ($i = 0; $i -lt 8; $i++) { Set-U32 (0x100 + 4 * $i) ([Convert]::ToUInt32($code[$i], 16)) }
    $t = [Text.Encoding]::ASCII.GetBytes('RVL_SDK - TEST'); [Array]::Copy($t, 0, $b, 0x120, $t.Length)
    $dol = Join-Path $tmp 'disc\sys\main.dol'; [IO.File]::WriteAllBytes($dol, $b)
    'x' | Out-File (Join-Path $tmp 'disc\files\test.map') -Encoding ascii

    $out = Join-Path $tmp 'out'
    $null = & $tool -Path (Join-Path $tmp 'disc') -OutDir $out
    $f = @(Import-Csv (Join-Path $out 'functions.csv')); $md = Get-Content (Join-Path $out 'report.md') -Raw
    # $f.Address pegaria o metodo Address do proprio array, nao a coluna
    $addr = @($f | ForEach-Object { $_.Address }) -join ','
    Assert-True ($addr -eq '0x80004000,0x80004008,0x80004018') 'resolve bl para frente e para tras'
    Assert-True ($md.Contains('(blr): 2')) 'conta os retornos'
    Assert-True ($md.Contains('(bctrl/blrl): 1')) 'conta chamadas indiretas'
    Assert-True ($md.Contains('Paired singles: 1')) 'conta paired singles'
    Assert-True ($md.Contains('files\test.map')) 'lista possivel arquivo de simbolos'
    Assert-True ($md.Contains('RVL_SDK - TEST')) 'encontra pista do SDK'

    $bad = Join-Path $tmp 'bad.dol'
    [IO.File]::WriteAllBytes($bad, (New-Object byte[] 0x140))
    $msg = ''; try { $null = & $tool -Path $bad -OutDir $out } catch { $msg = "$_" }
    Assert-True ($msg.Contains('Nao e um DOL')) 'rejeita arquivo que nao e DOL'
    [IO.File]::WriteAllBytes($bad, [byte[]]$b[0..0x10F])
    $msg = ''; try { $null = & $tool -Path $bad -OutDir $out } catch { $msg = "$_" }
    Assert-True ($msg.Contains('truncado')) 'rejeita DOL truncado'
    'Todos os testes passaram.'
} finally { Remove-Item -LiteralPath $tmp -Recurse -Force -Confirm:$false }
