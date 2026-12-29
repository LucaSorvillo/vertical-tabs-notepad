<#
.SYNOPSIS
    Genera le proiezioni C++/WinRT usate dalla mod:
      - Windows SDK (namespace Windows.*)
      - Windows App SDK (Microsoft.UI.*), dai metadati (.winmd) dei pacchetti NuGet ufficiali
      - con -Idl, anche le interfacce descritte in un file del progetto
.DESCRIPTION
    Oltre a Visual Studio e al Windows SDK non serve niente di installato: lo stesso sorgente dà lo stesso codice su qualunque PC
    e su GitHub Actions. I pacchetti hanno versione e impronta SHA-256 fisse, e di ognuno si tengono solo i metadati: nessun file
    di Microsoft entra nel progetto.
    La versione è quella del runtime che usa Esplora file (WinUI 3.2.1). Le interfacce pubbliche non cambiano da una versione
    all'altra, quindi il codice generato vale anche per i runtime più nuovi, come quello del Blocco note.
    Va eseguito nell'ambiente di Visual Studio (lo prepara build.ps1).
#>
[CmdletBinding()]
param(
    [Parameter(Mandatory)] [string] $OutDir,
    [string] $Idl,
    [switch] $Force
)
$ErrorActionPreference = 'Stop'
$ProgressPreference = 'SilentlyContinue' # la barra di avanzamento rallenta molto Invoke-WebRequest

$packages = @(
    @{
        Id = 'Microsoft.WindowsAppSDK.WinUI'; Version = '2.1.0'
        Sha256 = 'be85c72d5fb402167bb20710bcbc4854665fd60cdc1e530474e33f61c349ec0a'
        Files = @('metadata/Microsoft.UI.Xaml.winmd', 'metadata/Microsoft.UI.Text.winmd')
    }
    @{
        Id = 'Microsoft.WindowsAppSDK.InteractiveExperiences'; Version = '2.0.13'
        Sha256 = '8f7864e22ac2fab67dcc858faa0789061aa4df8a7329111ba2823435fdeda273'
        Files = @('metadata/10.0.18362.0/Microsoft.UI.winmd', 'metadata/10.0.18362.0/Microsoft.Graphics.winmd', 'metadata/10.0.18362.0/Microsoft.Foundation.winmd')
    }
    @{
        Id = 'Microsoft.WindowsAppSDK.Foundation'; Version = '2.0.21'
        Sha256 = '95262c02b885d228f2ccad5793dd2d2db49974ea014c060a83f52a4b0f05c5d4'
        Files = @('metadata/Microsoft.Windows.ApplicationModel.Resources.winmd')
    }
    # Microsoft.UI.Xaml.winmd fa riferimento ai tipi del controllo WebView2.
    @{
        Id = 'Microsoft.Web.WebView2'; Version = '1.0.4078.44'
        Sha256 = 'dc4d1d9168df26b830398303e50210b6e1729f6ce5a7ac69d2c766852f489962'
        Files = @('lib/Microsoft.Web.WebView2.Core.winmd')
    }
)

$kits = Join-Path ${env:ProgramFiles(x86)} 'Windows Kits\10'
$sdk = Get-ChildItem -LiteralPath (Join-Path $kits 'Include') -Directory |
    Where-Object { Test-Path (Join-Path $_.FullName 'cppwinrt\winrt\base.h') } |
    Sort-Object { [version]$_.Name } -Descending |
    Select-Object -First 1
if (-not $sdk) { throw 'Windows SDK con C++/WinRT non trovato (installa il Windows SDK da Visual Studio Installer).' }
$cppwinrt = Join-Path $kits "bin\$($sdk.Name)\x64\cppwinrt.exe"
if (-not (Test-Path $cppwinrt)) { throw "cppwinrt.exe non trovato: $cppwinrt" }

# Già generate con le stesse versioni?
$stamp = "cppwinrt=$($sdk.Name)"
foreach ($package in $packages) { $stamp += ";$($package.Id)=$($package.Version)" }
if ($Idl) { $stamp += ";$(Split-Path $Idl -Leaf)=$((Get-FileHash -LiteralPath $Idl -Algorithm SHA256).Hash)" }
$stampFile = Join-Path $OutDir 'projection.stamp'
if (-not $Force -and (Test-Path $stampFile) -and ((Get-Content -LiteralPath $stampFile -Raw).Trim() -eq $stamp)) {
    Write-Host 'Proiezioni C++/WinRT già aggiornate.'
    return
}

# I metadati dei pacchetti: si scaricano una volta sola, accanto alle proiezioni.
$metadataDir = Join-Path (Split-Path $OutDir -Parent) 'nuget'
$winmds = @()
Add-Type -AssemblyName System.IO.Compression.FileSystem
foreach ($package in $packages) {
    $folder = Join-Path $metadataDir "$($package.Id).$($package.Version)"
    $wanted = @($package.Files | ForEach-Object { Join-Path $folder (Split-Path $_ -Leaf) })
    $winmds += $wanted
    if (-not ($wanted | Where-Object { -not (Test-Path -LiteralPath $_) })) { continue }

    Write-Host "Scarico $($package.Id) $($package.Version) da nuget.org (solo metadati)..."
    if (Test-Path -LiteralPath $folder) { Remove-Item -LiteralPath $folder -Recurse -Force }
    New-Item -ItemType Directory -Force -Path $folder | Out-Null
    $id = $package.Id.ToLowerInvariant()
    $nupkg = Join-Path $folder 'package.zip'
    Invoke-WebRequest -UseBasicParsing -OutFile $nupkg -Uri "https://api.nuget.org/v3-flatcontainer/$id/$($package.Version)/$id.$($package.Version).nupkg"
    $hash = (Get-FileHash -LiteralPath $nupkg -Algorithm SHA256).Hash
    if ($hash -ne $package.Sha256) {
        Remove-Item -LiteralPath $folder -Recurse -Force
        throw "Il pacchetto $($package.Id) $($package.Version) non è quello atteso (SHA-256 $hash)."
    }
    $zip = [IO.Compression.ZipFile]::OpenRead($nupkg)
    try {
        foreach ($file in $package.Files) {
            $entry = $zip.GetEntry($file)
            if (-not $entry) { throw "$file non trovato nel pacchetto $($package.Id)." }
            [IO.Compression.ZipFileExtensions]::ExtractToFile($entry, (Join-Path $folder (Split-Path $file -Leaf)), $true)
        }
    } finally {
        $zip.Dispose()
    }
    Remove-Item -LiteralPath $nupkg -Force
}

Write-Host "Genero le proiezioni C++/WinRT (Windows SDK $($sdk.Name))..."
if (Test-Path $OutDir) { Remove-Item -LiteralPath $OutDir -Recurse -Force }
New-Item -ItemType Directory -Force -Path $OutDir | Out-Null

# Le interfacce descritte nel progetto: midlrt ne ricava i metadati, come per quelle di Microsoft.
if ($Idl) {
    $idlWinmd = Join-Path $OutDir "$([IO.Path]::GetFileNameWithoutExtension($Idl)).winmd"
    $contract = Get-ChildItem -LiteralPath (Join-Path $kits "References\$($sdk.Name)\Windows.Foundation.FoundationContract") -Directory |
        Sort-Object { [version]$_.Name } -Descending |
        Select-Object -First 1
    $midlArgs = @('/nologo', '/winrt', '/W1', '/char', 'signed', '/env', 'x64', '/nomidl', '/h', 'nul', '/winmd', $idlWinmd,
        '/metadata_dir', $contract.FullName, '/reference', (Join-Path $kits "UnionMetadata\$($sdk.Name)\Windows.winmd"))
    foreach ($winmd in $winmds) { $midlArgs += @('/reference', $winmd) }
    $midlOutput = & (Join-Path $kits "bin\$($sdk.Name)\x64\midlrt.exe") @midlArgs $Idl
    if ($LASTEXITCODE -ne 0) {
        $midlOutput | Write-Host
        throw "midlrt.exe terminato con codice $LASTEXITCODE"
    }
    $winmds += $idlWinmd
}

$cppwinrtArgs = @('-in', 'sdk')
foreach ($winmd in $winmds) { $cppwinrtArgs += @('-in', $winmd) }
& $cppwinrt @cppwinrtArgs -out $OutDir
if ($LASTEXITCODE -ne 0) { throw "cppwinrt.exe terminato con codice $LASTEXITCODE" }

Set-Content -LiteralPath $stampFile -Value $stamp -Encoding UTF8
Write-Host "Proiezioni generate in $OutDir"
