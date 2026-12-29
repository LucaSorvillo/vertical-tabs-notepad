<#
.SYNOPSIS
    Scrive e firma update.txt, l'allegato di ogni release da cui le app installate sanno qual è l'ultima versione.

.DESCRIPTION
    Le app installano solo quello che è descritto in un update.txt firmato con la chiave privata di chi pubblica
    (ECDSA P-256): chi entrasse nell'account di GitHub potrebbe cambiare i file di una release, ma non la firma.
    La chiave privata sta nell'archivio chiavi di Windows dell'utente ("VTabs update signing"), la stessa per
    VTabsExplorer e VTabsNotepad. Non è mai un file del repository, e si può esportare solo cifrata. Nelle app c'è
    quella pubblica (kPublicKey in Updater.cpp).

    Nome dell'app e versione si leggono da installer\*.iss. Questo script è identico nei due repository.

.EXAMPLE
    .\tools\New-UpdateFile.ps1 -CreateKey                      # una volta sola, prima della prima release
    .\tools\New-UpdateFile.ps1 -PublicKey                      # la chiave pubblica, da mettere in Updater.cpp
    .\tools\New-UpdateFile.ps1 -NotesEn 'Faster.' -NotesIt 'Più veloce.'   # dist\update.txt per l'installer in dist
#>
[CmdletBinding(DefaultParameterSetName = 'File')]
param(
    [Parameter(ParameterSetName = 'Create', Mandatory)] [switch] $CreateKey,
    [Parameter(ParameterSetName = 'Public', Mandatory)] [switch] $PublicKey,
    # Novità in una riga, per la finestra di aggiornamento
    [Parameter(ParameterSetName = 'File', Mandatory)] [string] $NotesEn,
    [Parameter(ParameterSetName = 'File', Mandatory)] [string] $NotesIt,
    [Parameter(ParameterSetName = 'File')] [string] $OutFile,
    # Per le prove (tools\test\Test-Update.ps1): un altro installer o un'altra versione, e l'intestazione di prova, che le app
    # accettano solo dal server di prova indicato in dev-update.txt.
    [Parameter(ParameterSetName = 'File')] [string] $Setup,
    [Parameter(ParameterSetName = 'File')] [string] $Version,
    [Parameter(ParameterSetName = 'File')] [string] $App,
    [Parameter(ParameterSetName = 'File')] [switch] $Test
)
$ErrorActionPreference = 'Stop'
$keyName = 'VTabs update signing'
$provider = [Security.Cryptography.CngProvider]::MicrosoftSoftwareKeyStorageProvider

function Get-PublicPart($Key) {
    $blob = $Key.Export([Security.Cryptography.CngKeyBlobFormat]::EccPublicBlob) # intestazione di 8 byte, poi X e Y
    $bytes = $blob[8..71]
    for ($i = 0; $i -lt 64; $i += 16) { ($bytes[$i..($i + 15)] | ForEach-Object { '0x{0:X2},' -f $_ }) -join ' ' }
}

if ($CreateKey) {
    if ([Security.Cryptography.CngKey]::Exists($keyName, $provider)) { throw "La chiave '$keyName' esiste già: le app installate riconoscono solo quella." }
    $parameters = New-Object Security.Cryptography.CngKeyCreationParameters
    $parameters.Provider = $provider
    $parameters.KeyUsage = [Security.Cryptography.CngKeyUsages]::Signing
    $parameters.ExportPolicy = [Security.Cryptography.CngExportPolicies]::AllowExport # (solo cifrata: per una copia di riserva)
    $key = [Security.Cryptography.CngKey]::Create([Security.Cryptography.CngAlgorithm]::ECDsaP256, $keyName, $parameters)
    'Chiave creata. Quella pubblica, per kPublicKey in Updater.cpp:'
    Get-PublicPart $key
    return
}
if (-not [Security.Cryptography.CngKey]::Exists($keyName, $provider)) { throw "Manca la chiave '$keyName' in questo utente di Windows (-CreateKey la crea)." }
$key = [Security.Cryptography.CngKey]::Open($keyName, $provider)
if ($PublicKey) { Get-PublicPart $key; return }

$root = Split-Path $PSScriptRoot -Parent
$iss = [IO.File]::ReadAllText((Get-ChildItem (Join-Path $root 'installer\*.iss') | Select-Object -First 1).FullName)
if (-not $App) { $App = [regex]::Match($iss, '#define AppShortName "([^"]+)"').Groups[1].Value }
if (-not $Version) { $Version = [regex]::Match($iss, '#define AppVersion "([^"]+)"').Groups[1].Value }
if (-not $App -or $Version -notmatch '^\d+\.\d+\.\d+$') { throw "Nome dell'app o versione non leggibili." }
$release = -not $Setup # quello da pubblicare
if ($release) { $Setup = Join-Path $root "dist\$App-$Version-setup.exe" }
if (-not (Test-Path -LiteralPath $Setup)) { throw "Manca l'installer: $Setup" }
if ($release) {
    # Con un numero di versione vecchio nell'eseguibile, l'app aggiornata riproporrebbe lo stesso aggiornamento a ogni avvio.
    $exe = Get-Item -LiteralPath (Join-Path $root "build\bin\$App.exe")
    $built = '{0}.{1}.{2}' -f $exe.VersionInfo.ProductMajorPart, $exe.VersionInfo.ProductMinorPart, $exe.VersionInfo.ProductBuildPart
    if ($built -ne $Version) { throw "$App.exe è la versione $built, l'installer la $Version`: prima build.ps1, poi l'installer." }
    if ((Get-Item -LiteralPath $Setup).LastWriteTimeUtc -lt $exe.LastWriteTimeUtc) { throw "L'installer è più vecchio di $App.exe: va rifatto." }
}
if (-not $OutFile) { $OutFile = Join-Path $root 'dist\update.txt' }

$lines = @(
    $(if ($Test) { "$App-update-test 1" } else { "$App-update 1" })
    "version $Version"
    "file $App-$Version-setup.exe"
    "size $((Get-Item -LiteralPath $Setup).Length)"
    "sha256 $((Get-FileHash -LiteralPath $Setup -Algorithm SHA256).Hash.ToLowerInvariant())"
    "notes-en $(($NotesEn -replace '\s+', ' ').Trim())"
    "notes-it $(($NotesIt -replace '\s+', ' ').Trim())"
)
# La firma copre tutti i byte che la precedono, a capo compreso.
$utf8 = New-Object Text.UTF8Encoding $false
$body = $utf8.GetBytes(($lines -join "`n") + "`n")
$dsa = New-Object Security.Cryptography.ECDsaCng $key
$dsa.HashAlgorithm = [Security.Cryptography.CngAlgorithm]::Sha256
$signature = $dsa.SignData($body)
if (-not $dsa.VerifyData($body, $signature)) { throw 'La firma appena fatta non torna.' }
[IO.File]::WriteAllBytes($OutFile, $body + $utf8.GetBytes("signature $([Convert]::ToBase64String($signature))`n"))
"$(Split-Path $OutFile -Leaf): $App $Version, firmato."
