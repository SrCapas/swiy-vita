<#
.SYNOPSIS
  Analisa um executavel de Wii/GameCube (DOL, PowerPC big-endian). Generico: serve para qualquer jogo.
.DESCRIPTION
  Somente leitura sobre a entrada. Nao extrai nem converte codigo do jogo.
  Gera em -OutDir: report.md e functions.csv.
.PARAMETER Path
  O main.dol ou a pasta do disco ja extraido (procura main.dol e arquivos que costumam ter simbolos).
.EXAMPLE
  .\Analyze-WiiDol.ps1 -Path C:\swiy-vita\input\wii
#>
[CmdletBinding()]
param(
    [Parameter(Mandatory = $true)][string]$Path,
    [string]$OutDir = (Join-Path (Split-Path $PSScriptRoot -Parent) 'out\wii')
)
$ErrorActionPreference = 'Stop'

if (-not ('WiiDolV1.Analyzer' -as [type])) {
Add-Type -TypeDefinition @'
using System;
using System.Collections.Generic;
using System.IO;
using System.Text;

namespace WiiDolV1 {
  public class Section { public string Name; public uint Off, Addr, Size; public bool IsCode; }
  public class Func { public uint Addr; public string Source; }

  public class Analyzer {
    byte[] d;
    public uint Entry, BssAddr, BssSize;
    public List<Section> Sections = new List<Section>();
    public SortedDictionary<uint, Func> Funcs = new SortedDictionary<uint, Func>();
    public Dictionary<string, List<string>> Hints = new Dictionary<string, List<string>>();
    public int Instructions, Returns, IndirectCalls, PairedSingle, Fpu;

    uint U32(long o) {
      return ((uint)d[o] << 24) | ((uint)d[o + 1] << 16) | ((uint)d[o + 2] << 8) | d[o + 3];
    }
    bool InCode(uint a) {
      foreach (Section s in Sections) if (s.IsCode && a >= s.Addr && a - s.Addr < s.Size) return true;
      return false;
    }
    void AddFunc(uint a, string source) {
      if ((a & 3) == 0 && InCode(a) && !Funcs.ContainsKey(a)) Funcs[a] = new Func { Addr = a, Source = source };
    }

    public Analyzer(string file, string[] keywords) {
      d = File.ReadAllBytes(file);
      if (d.Length < 0x100) throw new InvalidDataException("Nao e um DOL: arquivo menor que o cabecalho.");
      for (int i = 0; i < 18; i++) {
        uint off = U32(i * 4), addr = U32(0x48 + i * 4), size = U32(0x90 + i * 4);
        if (size == 0) continue;
        if (off < 0x100 || addr < 0x80000000) throw new InvalidDataException("Nao e um DOL valido: secao " + i + " inconsistente.");
        if ((long)off + size > d.Length) throw new InvalidDataException("DOL truncado: secao " + i + " passa do fim do arquivo.");
        Sections.Add(new Section { Name = i < 7 ? "text" + i : "data" + (i - 7), Off = off, Addr = addr, Size = size, IsCode = i < 7 });
      }
      BssAddr = U32(0xD8); BssSize = U32(0xDC); Entry = U32(0xE0);
      if (!InCode(Entry)) throw new InvalidDataException("Nao e um DOL valido: entry point fora do codigo.");
      Scan(); FindHints(keywords);
    }

    void Scan() {
      AddFunc(Entry, "entry");
      foreach (Section s in Sections) {
        if (!s.IsCode) continue;
        for (uint i = 0; i + 4 <= s.Size; i += 4) {
          uint w = U32((long)s.Off + i), pc = s.Addr + i, op = w >> 26;
          Instructions++;
          if (w == 0x4E800020) Returns++;                               // blr
          else if (w == 0x4E800421 || w == 0x4E800021) IndirectCalls++; // bctrl, blrl
          else if (op == 18 && (w & 1) != 0) {                          // bl, bla
            uint li = w & 0x03FFFFFC;
            if ((li & 0x02000000) != 0) li |= 0xFC000000;
            AddFunc((w & 2) != 0 ? li : unchecked(pc + li), "bl");
          }
          else if (op == 4 || op == 56 || op == 57 || op == 60 || op == 61) PairedSingle++;
          else if (op == 59 || op == 63 || (op >= 48 && op <= 55)) Fpu++;
        }
      }
    }

    void FindHints(string[] keywords) {
      StringBuilder sb = new StringBuilder();
      for (int i = 0; i <= d.Length; i++) {
        if (i < d.Length && d[i] >= 32 && d[i] < 127) { if (sb.Length < 160) sb.Append((char)d[i]); continue; }
        if (sb.Length >= 5) {
          string s = sb.ToString();
          foreach (string k in keywords) {
            if (s.IndexOf(k, StringComparison.Ordinal) < 0) continue;
            List<string> l;
            if (!Hints.TryGetValue(k, out l)) Hints[k] = l = new List<string>();
            if (l.Count < 40 && !l.Contains(s)) l.Add(s);
          }
        }
        sb.Length = 0;
      }
    }
  }
}
'@
}

# --- Entrada: arquivo ou pasta do disco extraido ---
$item = Get-Item -LiteralPath $Path
$candidates = @()
if ($item.PSIsContainer) {
    $root = $item.FullName
    $files = @(Get-ChildItem -LiteralPath $root -Recurse -File)
    $dols = @($files | Where-Object { $_.Name -eq 'main.dol' })
    if ($dols.Count -ne 1) { throw "Esperava um main.dol em $root, mas encontrei $($dols.Count). Passe o arquivo em -Path." }
    $item = $dols[0]
    $candidates = @($files | Where-Object { $_.Extension -in '.map', '.elf', '.sel', '.rel', '.rso', '.str' })
}

$keywords = 'RVL_SDK', 'Dolphin SDK', 'Metrowerks', 'RenderWare', 'Bink', 'CRIWARE', 'Havok', 'Lua ', 'zlib', 'inflate ',
    'WPAD', 'KPAD', 'Classic Controller'
$a = New-Object WiiDolV1.Analyzer($item.FullName, [string[]]$keywords)

# --- Saida ---
$null = New-Item -ItemType Directory -Force -Path $OutDir
$a.Funcs.Values | Select-Object @{n='Address';e={'0x{0:X8}' -f $_.Addr}}, Source |
    Export-Csv (Join-Path $OutDir 'functions.csv') -NoTypeInformation -Encoding UTF8

$codeBytes = ($a.Sections | Where-Object IsCode | Measure-Object Size -Sum).Sum
$r = @(
    "# Analise: $($item.Name)", ''
    "- SHA-256: ``$((Get-FileHash -LiteralPath $item.FullName -Algorithm SHA256).Hash)``"
    "- Tamanho: $($item.Length) bytes"
    ('- Entry point: 0x{0:X8} | BSS: 0x{1:X8}, {2} bytes' -f $a.Entry, $a.BssAddr, $a.BssSize), ''
    '## Tamanho do codigo', ''
    "- Codigo: $codeBytes bytes, $($a.Instructions) palavras de instrucao"
    "- Funcoes conhecidas (alvos de bl): $($a.Funcs.Count)"
    "- Instrucoes de retorno (blr): $($a.Returns)"
    "- Chamadas indiretas (bctrl/blrl): $($a.IndirectCalls)"
    "- Paired singles: $($a.PairedSingle) | FPU: $($a.Fpu)", ''
    '> Contagens sao estimativas. Funcoes chamadas so por ponteiro nao aparecem.', ''
    '## Possiveis fontes de simbolos no disco', ''
    '> Um DOL nunca contem simbolos. Eles so podem vir de arquivos como estes, que ainda precisam ser verificados.', ''
)
if ($candidates.Count) {
    $r += $candidates | ForEach-Object { "- ``$($_.FullName.Substring($root.Length).TrimStart('\'))`` ($($_.Length) bytes)" }
} else { $r += '- Nenhuma encontrada (ou foi informado so o main.dol).' }
$r += '', '## Secoes', '', '| Nome | Endereco | Tamanho |', '|---|---|---|'
$r += $a.Sections | ForEach-Object { '| {0} | 0x{1:X8} | {2} |' -f $_.Name, $_.Addr, $_.Size }
$r += '', '## Pistas de compilador, bibliotecas e controles', ''
if ($a.Hints.Count) {
    $r += foreach ($k in $a.Hints.Keys) { foreach ($s in $a.Hints[$k]) { "- **$($k.Trim())**: ``$($s.Replace('`', "'"))``" } }
} else { $r += '- Nenhuma encontrada.' }
$report = Join-Path $OutDir 'report.md'
$r | Out-File -LiteralPath $report -Encoding utf8

"Possiveis arquivos de simbolos: $($candidates.Count)"
"Codigo: $codeBytes bytes | Funcoes conhecidas: $($a.Funcs.Count) | Chamadas indiretas: $($a.IndirectCalls)"
"Relatorio: $report"
