# Empacota o que pode ir para o outro computador: documentos, ferramentas, runtime, testes e pacote.
# Usa lista de permitidos: jogo, ISO, codigo gerado, compiladores e projetos de terceiros ficam de fora.
param([string]$Root = (Split-Path $PSScriptRoot -Parent), [string]$Folder = 'swiy-vita')
$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName System.IO.Compression, System.IO.Compression.FileSystem

$dirs = 'tools', 'src', 'tests', 'ps2rc-pack', 'config', 'patches', 'bench', 'out\briefs'
$ext = '.md', '.txt', '.ps1', '.py', '.c', '.cpp', '.h', '.hpp', '.s', '.inl', '.def', '.toml', '.json', '.psd1', '.patch', '.cmake'
$maxBytes = 1MB

$files = @(Get-ChildItem $Root -File | Where-Object { $_.Extension -in '.md', '.gitignore', '.gitattributes' })
$skipped = @()
foreach ($d in $dirs) {
    $p = Join-Path $Root $d
    if (-not (Test-Path $p)) { continue }
    foreach ($f in Get-ChildItem $p -Recurse -File) {
        if ($f.FullName -match '\\(__pycache__|build[^\\]*|generated[^\\]*)\\' -and $f.FullName -notmatch '\\tests\\build\\') { continue }
        if ($f.Extension -in $ext -and $f.Length -le $maxBytes) { $files += $f }
        else { $skipped += $f }
    }
}

$outDir = Join-Path $Root 'out\transferencia'
New-Item -ItemType Directory -Force $outDir | Out-Null
$zipPath = Join-Path $outDir ('{0}-{1:yyyy-MM-dd-HHmm}.zip' -f $Folder, (Get-Date))
if (Test-Path $zipPath) { throw "Ja existe: $zipPath" }
$zip = [IO.Compression.ZipFile]::Open($zipPath, 'Create')
try {
    foreach ($f in $files) {
        $name = "$Folder/" + $f.FullName.Substring($Root.TrimEnd('\').Length + 1).Replace('\', '/')
        [void][IO.Compression.ZipFileExtensions]::CreateEntryFromFile($zip, $f.FullName, $name)
    }
} finally { $zip.Dispose() }

"$($files.Count) arquivos, $([math]::Round((Get-Item $zipPath).Length / 1KB)) KB: $zipPath"
$skipped | ForEach-Object { "ficou de fora: $($_.FullName.Substring($Root.Length + 1)) ($($_.Length) bytes)" }
