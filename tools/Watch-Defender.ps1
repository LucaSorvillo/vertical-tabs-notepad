<#
.SYNOPSIS
    Prima di pubblicare: i file della release, installati e in uso, vengono segnalati da Microsoft Defender?

.DESCRIPTION
    La scansione a mano usa solo quello che c'è sul PC. Il giudizio che conta arriva dal servizio online, qualche minuto dopo
    che un file nuovo è stato visto (per esempio perché un installer l'ha scritto): allora Defender mette in quarantena
    l'eseguibile e toglie "Avvia con Windows". È successo a una build di VTabsNotepad 1.4.0, pulita alla scansione: vedi
    DESIGN-NOTES, "Aggiornamenti".

    Da lanciare dopo aver installato e avviato l'app con l'installer da pubblicare (se in esecuzione non c'è quella copia, lo
    dice e si ferma). Per tutto il tempo indicato rilegge ogni minuto eseguibile, mod e installer, e guarda gli eventi di
    Defender. Si ferma al primo rilevamento (uscita 1); se non ce ne sono dice che i file sono ancora quelli e che l'app è
    ancora in funzione (uscita 0). Non cambia nessuna impostazione di Defender.

    Se un file viene segnalato non si pubblica: è un falso positivo da far correggere a Microsoft, con
    https://www.microsoft.com/wdsi/filesubmission (serve un account Microsoft). Questo script è identico nei due repository.

.PARAMETER NotInstalled
    Guarda solo i file, senza una copia installata: per una prova veloce, non per decidere se pubblicare.

.EXAMPLE
    .\tools\Watch-Defender.ps1                                         # 40 minuti
    .\tools\Watch-Defender.ps1 -Minutes 20 -Since '2026-12-29 00:36'   # contano anche gli eventi da quell'ora
#>
[CmdletBinding()]
param([int] $Minutes = 40, [datetime] $Since = (Get-Date), [switch] $NotInstalled)
$ErrorActionPreference = 'Stop'

$root = Split-Path $PSScriptRoot -Parent
$iss = [IO.File]::ReadAllText((Get-ChildItem (Join-Path $root 'installer\*.iss') | Select-Object -First 1).FullName)
$app = [regex]::Match($iss, '#define AppShortName "([^"]+)"').Groups[1].Value
$version = [regex]::Match($iss, '#define AppVersion "([^"]+)"').Groups[1].Value
$files = @("build\bin\$app.exe", "build\bin\${app}Mod.dll", "dist\$app-$version-setup.exe" | ForEach-Object { Join-Path $root $_ })
$installed = Join-Path $env:LOCALAPPDATA "Programs\$app\$app.exe"
if (-not $NotInstalled) { $files += $installed, (Join-Path (Split-Path $installed) "${app}Mod.dll") }
$hashes = @{}
foreach ($file in $files) { $hashes[$file] = (Get-FileHash -LiteralPath $file).Hash } # (se ne manca uno, si ferma qui)
function Test-Running { (Get-Process $app -ErrorAction SilentlyContinue).Path -eq $installed }
if (-not $NotInstalled) {
    if ($hashes[$files[0]] -ne $hashes[$files[3]] -or $hashes[$files[1]] -ne $hashes[$files[4]]) { throw 'La copia installata non è quella appena compilata.' }
    if (-not (Test-Running)) { throw 'La copia installata non è in esecuzione.' }
}

$status = Get-MpComputerStatus
if (-not $status.RealTimeProtectionEnabled -or (Get-MpPreference).MAPSReporting -eq 0) {
    throw 'La protezione in tempo reale o quella online di Defender è spenta: così la prova non direbbe niente.'
}

function Get-Detections {
    Get-WinEvent -FilterHashtable @{ LogName = 'Microsoft-Windows-Windows Defender/Operational'; Id = 1116, 1117; StartTime = $Since } -ErrorAction SilentlyContinue |
        Sort-Object TimeCreated | ForEach-Object {
            $data = @{}
            ([xml]$_.ToXml()).Event.EventData.Data | Where-Object { $_.Name } | ForEach-Object { $data[$_.Name] = $_.'#text' }
            if ($data['Path'] -match [regex]::Escape($app)) { [pscustomobject]@{ Time = $_.TimeCreated; Threat = $data['Threat Name']; Action = $data['Action Name'] } }
        }
}

$end = (Get-Date).AddMinutes($Minutes)
"$app $version`: guardia fino alle $($end.ToString('HH:mm')), eventi di Defender dalle $($Since.ToString('HH:mm:ss'))"
$next = Get-Date
while ((Get-Date) -lt $end) {
    if (@(Get-Detections).Count) {
        Start-Sleep -Seconds 25 # (l'azione arriva una ventina di secondi dopo il primo evento)
        'SEGNALATO: non va pubblicato.'
        Get-Detections | ForEach-Object { '  {0:HH:mm:ss} {1}, azione: {2}' -f $_.Time, $_.Threat, $_.Action }
        exit 1
    }
    if ((Get-Date) -ge $next) {
        $next = (Get-Date).AddMinutes(1)
        foreach ($file in $files) { [void](Get-FileHash -LiteralPath $file -ErrorAction SilentlyContinue) } # un accesso: il verdetto arrivato si applica
    }
    Start-Sleep -Seconds 5
}
$changed = @($files | Where-Object { -not (Test-Path -LiteralPath $_) -or (Get-FileHash -LiteralPath $_).Hash -ne $hashes[$_] })
if ($changed.Count) { throw "Durante la guardia sono cambiati o spariti: $(($changed | Split-Path -Leaf) -join ', ')." }
if (-not $NotInstalled -and -not (Test-Running)) { throw 'Alla fine la copia installata non era più in esecuzione.' }
"nessun rilevamento in $Minutes minuti, i file sono gli stessi$(if (-not $NotInstalled) { ' e la copia installata è in funzione' })."
