<#
.SYNOPSIS
  Analisa um executavel de PS2 (ELF32 MIPS little-endian). Generico: serve para qualquer jogo.
.DESCRIPTION
  Somente leitura sobre a entrada. Nao extrai nem converte codigo do jogo.
  Gera em -OutDir: report.md, functions.csv e syscalls.csv.
.PARAMETER Path
  O executavel (SLUS_xxx.xx, SLES_xxx.xx...) ou a pasta do disco com SYSTEM.CNF.
.EXAMPLE
  .\Analyze-Ps2Elf.ps1 -Path C:\swiy-vita\input\SLUS_123.45
#>
[CmdletBinding()]
param(
    [Parameter(Mandatory = $true)][string]$Path,
    [string]$OutDir = (Join-Path (Split-Path $PSScriptRoot -Parent) 'out')
)
$ErrorActionPreference = 'Stop'

if (-not ('Ps2ElfV1.Analyzer' -as [type])) {
Add-Type -TypeDefinition @'
using System;
using System.Collections.Generic;
using System.IO;
using System.Text;

namespace Ps2ElfV1 {
  public class Section { public string Name; public uint NameOff, Type, Flags, Addr, Off, Size, Link, EntSize; }
  public class Segment { public uint Type, Off, VAddr, FileSize, MemSize, Flags; }
  public class Func { public uint Addr, Size; public string Name, Source; }
  public class Region { public uint Off, Addr, Size; }

  public class Analyzer {
    byte[] d;
    public uint Entry, Flags;
    public List<Section> Sections = new List<Section>();
    public List<Segment> Segments = new List<Segment>();
    public List<Region> Code = new List<Region>();
    public SortedDictionary<uint, Func> Funcs = new SortedDictionary<uint, Func>();
    public SortedDictionary<int, int> Syscalls = new SortedDictionary<int, int>();
    public Dictionary<string, List<string>> Hints = new Dictionary<string, List<string>>();
    public int SymbolCount, FuncSymbols, Instructions, Returns, UnknownSyscalls, Mmi, Vu0, Fpu;
    public bool HasMdebug, HasDwarf;

    uint U32(long o) {
      if (o < 0 || o + 4 > d.Length) throw new InvalidDataException("Arquivo truncado no offset 0x" + o.ToString("X"));
      return BitConverter.ToUInt32(d, (int)o);
    }
    int U16(long o) {
      if (o < 0 || o + 2 > d.Length) throw new InvalidDataException("Arquivo truncado no offset 0x" + o.ToString("X"));
      return BitConverter.ToUInt16(d, (int)o);
    }
    string Str(long o) {
      if (o < 0 || o >= d.Length) return "";
      int e = (int)o;
      while (e < d.Length && d[e] != 0 && e - o < 1024) e++;
      return Encoding.ASCII.GetString(d, (int)o, e - (int)o);
    }
    bool InCode(uint a) {
      foreach (Region r in Code) if (a >= r.Addr && a - r.Addr < r.Size) return true;
      return false;
    }

    public Analyzer(string file, string[] keywords) {
      d = File.ReadAllBytes(file);
      if (d.Length < 52 || d[0] != 0x7F || d[1] != 'E' || d[2] != 'L' || d[3] != 'F')
        throw new InvalidDataException("Nao e um arquivo ELF.");
      if (d[4] != 1 || d[5] != 1 || U16(18) != 8)
        throw new InvalidDataException("E um ELF, mas nao e MIPS 32-bit little-endian (PS2).");
      Entry = U32(24); Flags = U32(36);
      ReadHeaders(); ReadSymbols(); Scan(); FindHints(keywords);
    }

    void ReadHeaders() {
      long ph = U32(28), sh = U32(32);
      int phSize = U16(42), phNum = U16(44), shSize = U16(46), shNum = U16(48), shStr = U16(50);
      for (int i = 0; ph != 0 && i < phNum; i++) {
        long o = ph + (long)i * phSize;
        Segments.Add(new Segment { Type = U32(o), Off = U32(o + 4), VAddr = U32(o + 8),
          FileSize = U32(o + 16), MemSize = U32(o + 20), Flags = U32(o + 24) });
      }
      for (int i = 0; sh != 0 && i < shNum; i++) {
        long o = sh + (long)i * shSize;
        Sections.Add(new Section { NameOff = U32(o), Type = U32(o + 4), Flags = U32(o + 8), Addr = U32(o + 12),
          Off = U32(o + 16), Size = U32(o + 20), Link = U32(o + 24), EntSize = U32(o + 36) });
      }
      foreach (Section s in Sections) {
        s.Name = shStr < Sections.Count ? Str((long)Sections[shStr].Off + s.NameOff) : "";
        if (s.Name == ".mdebug") HasMdebug = true;
        if (s.Name.StartsWith(".debug")) HasDwarf = true;
        if (s.Type == 1 && (s.Flags & 4) != 0 && s.Size > 0) AddCode(s.Off, s.Addr, s.Size);
      }
      // Sem secoes de codigo: usa os segmentos executaveis (pode incluir dados).
      if (Code.Count == 0)
        foreach (Segment g in Segments)
          if (g.Type == 1 && (g.Flags & 1) != 0 && g.FileSize > 0) AddCode(g.Off, g.VAddr, g.FileSize);
    }
    void AddCode(uint off, uint addr, uint size) {
      if ((long)off + size > d.Length) throw new InvalidDataException("Regiao de codigo passa do fim do arquivo.");
      Code.Add(new Region { Off = off, Addr = addr, Size = size });
    }

    void ReadSymbols() {
      foreach (Section s in Sections) {
        if (s.Type != 2 || s.Link >= Sections.Count) continue;
        long str = Sections[(int)s.Link].Off;
        for (long o = s.Off; o + 16 <= (long)s.Off + s.Size; o += 16) {
          uint nameOff = U32(o);
          if (nameOff == 0) continue;
          SymbolCount++;
          uint addr = U32(o + 4), size = U32(o + 8);
          if ((d[o + 12] & 15) != 2 || !InCode(addr)) continue;
          FuncSymbols++;
          Funcs[addr] = new Func { Addr = addr, Size = size, Name = Str(str + nameOff), Source = "symbol" };
        }
      }
    }

    void AddFunc(uint a, string source) {
      if (InCode(a) && !Funcs.ContainsKey(a)) Funcs[a] = new Func { Addr = a, Name = "", Source = source };
    }

    void Scan() {
      AddFunc(Entry, "entry");
      foreach (Region r in Code) {
        for (uint i = 0; i + 4 <= r.Size; i += 4) {
          uint w = U32((long)r.Off + i), pc = r.Addr + i, op = w >> 26;
          Instructions++;
          if (w == 0x03E00008) Returns++;                       // jr $ra
          else if (op == 3) AddFunc(((pc + 4) & 0xF0000000) | ((w & 0x03FFFFFF) << 2), "jal");
          else if (op == 0x1C) Mmi++;
          else if (op == 0x12 || op == 0x36 || op == 0x3E) Vu0++; // COP2, LQC2, SQC2
          else if (op == 0x11 || op == 0x31 || op == 0x39) Fpu++; // COP1, LWC1, SWC1
          else if ((w & 0xFC00003F) == 0x0C) {
            // Procura "addiu $v1,$zero,N" nas instrucoes anteriores.
            bool found = false;
            for (uint b = 4; b <= 16 && b <= i; b += 4) {
              uint p = U32((long)r.Off + i - b);
              if ((p >> 16) == 0x2403) {
                int n = (short)(p & 0xFFFF), c;
                Syscalls.TryGetValue(n, out c); Syscalls[n] = c + 1;
                found = true; break;
              }
            }
            if (!found) UnknownSyscalls++;
          }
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
            if (l.Count < 5 && !l.Contains(s)) l.Add(s);
          }
        }
        sb.Length = 0;
      }
    }
  }
}
'@
}

# --- Entrada: arquivo ou pasta do disco ---
$item = Get-Item -LiteralPath $Path
if ($item.PSIsContainer) {
    $cnf = Join-Path $item.FullName 'SYSTEM.CNF'
    if (-not (Test-Path -LiteralPath $cnf)) { throw "SYSTEM.CNF nao encontrado em $($item.FullName)" }
    $boot = [regex]::Match((Get-Content -LiteralPath $cnf -Raw), 'BOOT2\s*=\s*cdrom0:\\*([^;\s]+)')
    if (-not $boot.Success) { throw 'SYSTEM.CNF nao tem uma linha BOOT2 reconhecida.' }
    $item = Get-Item -LiteralPath (Join-Path $item.FullName $boot.Groups[1].Value)
}

$keywords = 'PsIIlib', 'GCC: (', 'MW MIPS', 'Metrowerks', 'SN Systems', 'RenderWare', 'Bink', 'CRIWARE', 'Havok', 'Lua ', 'zlib', 'inflate '
$a = New-Object Ps2ElfV1.Analyzer($item.FullName, [string[]]$keywords)

$names = @{ 2='SetGsCrt'; 4='Exit'; 6='LoadExecPS2'; 7='ExecPS2'; 16='AddIntcHandler'; 18='AddDmacHandler'
  20='EnableIntc'; 21='DisableIntc'; 22='EnableDmac'; 23='DisableDmac'; 32='CreateThread'; 33='DeleteThread'
  34='StartThread'; 35='ExitThread'; 36='ExitDeleteThread'; 37='TerminateThread'; 41='ChangeThreadPriority'
  43='RotateThreadReadyQueue'; 47='GetThreadId'; 48='ReferThreadStatus'; 50='SleepThread'; 51='WakeupThread'
  60='SetupThread'; 61='SetupHeap'; 62='EndOfHeap'; 64='CreateSema'; 65='DeleteSema'; 66='SignalSema'
  68='WaitSema'; 69='PollSema'; 71='ReferSemaStatus'; 100='FlushCache'; 112='GsGetIMR'; 113='GsPutIMR'
  116='SetSyscall'; 118='SifDmaStat'; 119='SifSetDma'; 120='SifSetDChain'; 121='SifSetReg'; 122='SifGetReg' }

# --- Saida ---
$null = New-Item -ItemType Directory -Force -Path $OutDir
$a.Funcs.Values | Select-Object @{n='Address';e={'0x{0:X8}' -f $_.Addr}}, Size, Name, Source |
    Export-Csv (Join-Path $OutDir 'functions.csv') -NoTypeInformation -Encoding UTF8
$sys = foreach ($k in $a.Syscalls.Keys) {
    $n = $names[[Math]::Abs($k)]
    if (-not $n) { $n = '?' } elseif ($k -lt 0) { $n = "$n (interrupt)" }
    [pscustomobject]@{ Number = $k; Name = $n; Sites = $a.Syscalls[$k] }
}
@($sys) | Export-Csv (Join-Path $OutDir 'syscalls.csv') -NoTypeInformation -Encoding UTF8

$codeBytes = ($a.Code | Measure-Object Size -Sum).Sum
$verdict = if ($a.FuncSymbols -gt 0) { "SIM: $($a.FuncSymbols) funcoes com nome" }
           elseif ($a.HasMdebug -or $a.HasDwarf) { 'Sem tabela de funcoes, mas ha secoes de debug para investigar' }
           else { 'NAO: executavel sem simbolos' }

$r = @(
    "# Analise: $($item.Name)", ''
    "- SHA-256: ``$((Get-FileHash -LiteralPath $item.FullName -Algorithm SHA256).Hash)``"
    "- Tamanho: $($item.Length) bytes"
    ('- Entry point: 0x{0:X8} | e_flags: 0x{1:X8}' -f $a.Entry, $a.Flags)
    "- **Simbolos: $verdict** (total de simbolos: $($a.SymbolCount))"
    "- Secoes de debug: .mdebug=$($a.HasMdebug), DWARF=$($a.HasDwarf)", ''
    '## Tamanho do codigo', ''
    "- Codigo: $codeBytes bytes, $($a.Instructions) palavras de instrucao"
    "- Funcoes conhecidas (simbolos + alvos de jal): $($a.Funcs.Count)"
    "- Instrucoes de retorno (jr ra): $($a.Returns)"
    "- MMI: $($a.Mmi) | VU0/COP2: $($a.Vu0) | FPU: $($a.Fpu)"
    "- Syscalls distintas: $($a.Syscalls.Count) | sem numero identificado: $($a.UnknownSyscalls)", ''
    '> Contagens sao estimativas. Funcoes chamadas so por ponteiro nao aparecem, e dados no meio do codigo podem gerar falsos positivos.', ''
    '## Segmentos', '', '| Tipo | VAddr | Arquivo | Memoria | Flags |', '|---|---|---|---|---|'
)
$r += $a.Segments | ForEach-Object { '| {0} | 0x{1:X8} | {2} | {3} | {4} |' -f $_.Type, $_.VAddr, $_.FileSize, $_.MemSize, $_.Flags }
$r += '', '## Secoes', '', '| Nome | Endereco | Tamanho |', '|---|---|---|'
$r += $a.Sections | Where-Object { $_.Name } | ForEach-Object { '| {0} | 0x{1:X8} | {2} |' -f $_.Name, $_.Addr, $_.Size }
$r += '', '## Pistas de compilador e bibliotecas', ''
if ($a.Hints.Count) {
    $r += foreach ($k in $a.Hints.Keys) { foreach ($s in $a.Hints[$k]) { "- **$($k.Trim())**: ``$($s.Replace('`', "'"))``" } }
} else { $r += '- Nenhuma encontrada.' }
$report = Join-Path $OutDir 'report.md'
$r | Out-File -LiteralPath $report -Encoding utf8

"Simbolos: $verdict"
"Codigo: $codeBytes bytes | Funcoes conhecidas: $($a.Funcs.Count) | Syscalls distintas: $($a.Syscalls.Count)"
"Relatorio: $report"
