<#
.SYNOPSIS
    Controlla i file di una versione prima di pubblicarli (dopo build.ps1 -Installer):
      - nome, editore e numero di versione uguali nell'app, nella mod e nell'installer
      - nell'app e nella mod, nessun percorso del PC che li ha compilati
    Esce con 1 se qualcosa non va.
#>
[CmdletBinding()]
param()
$ErrorActionPreference = 'Stop'
$root = Split-Path $PSScriptRoot -Parent
$iss = Get-Content -LiteralPath (Get-ChildItem -LiteralPath (Join-Path $root 'installer') -Filter *.iss).FullName -Raw -Encoding UTF8
function Get-Define([string] $Name) { [regex]::Match($iss, "#define $Name `"([^`"]+)`"").Groups[1].Value }
$version = Get-Define 'AppVersion'
$files = @(
    (Join-Path $root "build\bin\$(Get-Define 'AppExe')"),
    (Join-Path $root "build\bin\$(Get-Define 'AppMod')"),
    (Join-Path $root "dist\$(Get-Define 'AppShortName')-$version-setup.exe")
)
$expected = [ordered]@{
    ProductName = Get-Define 'AppName'
    CompanyName = Get-Define 'AppPublisher'
    ProductVersion = $version
    FileVersion = "$version.0"
}

$problems = 0
foreach ($file in $files) {
    $info = (Get-Item -LiteralPath $file).VersionInfo
    $wrong = @($expected.Keys | Where-Object { "$($info.$_)".Trim() -cne $expected[$_] } |
            ForEach-Object { "$_ è '$("$($info.$_)".Trim())' invece di '$($expected[$_])'" })
    # Percorsi come C:\cartella\file, nei due modi in cui un eseguibile contiene testo (un byte o due per carattere).
    # L'installer è un programma di Inno Setup con i nostri file compressi dentro: i percorsi che contiene sono del suo autore.
    if ($file -notlike '*-setup.exe') {
        $bytes = [Text.Encoding]::GetEncoding(28591).GetString([IO.File]::ReadAllBytes($file))
        $wrong += @([regex]::Matches($bytes, '(?<![A-Za-z])[A-Za-z]:\\[\x20-\x7e]{6,}|(?<![A-Za-z]\x00)[A-Za-z]\x00:\x00\\\x00(?:[\x20-\x7e]\x00){6,}') |
                ForEach-Object { "contiene il percorso '$($_.Value -replace '\x00', '')'" } | Select-Object -Unique)
    }
    if ($wrong.Count) { $problems += $wrong.Count }
    "$(Split-Path $file -Leaf): $(if ($wrong.Count) { $wrong -join '; ' } else { "a posto ($($info.FileDescription.Trim()), $version)" })"
}
if ($problems) { Write-Host "Problemi: $problems" -ForegroundColor Red; exit 1 }
Write-Host 'I file si possono pubblicare.' -ForegroundColor Green
