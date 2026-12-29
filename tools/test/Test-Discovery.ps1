<#
.SYNOPSIS
    "Esci" e ritorno della mod nelle finestre già aperte del Blocco note, come succede anche con un aggiornamento.

.DESCRIPTION
    Su una finestra di prova, due volte (la seconda ridotta a icona mentre la mod entra):
      - con "Esci" la mod esce dal processo e la finestra torna quella del Blocco note;
      - la tray riparte: colonna, barra dei menu nella riga del titolo, editor, barre di scorrimento e pulsanti tornano
        esattamente dov'erano.
    Con -NoUia è come se UI Automation non rispondesse (può succedere: vedi DESIGN-NOTES): la barra delle schede si trova con
    il layout, e la barra dei menu tiene il colore del Blocco note.
    Anche le altre finestre del Blocco note restano senza schede verticali per qualche secondo, come con "Esci".

.EXAMPLE
    .\tools\test\Test-Discovery.ps1
    .\tools\test\Test-Discovery.ps1 -NoUia
#>
param([switch] $NoUia)
$ErrorActionPreference = 'Stop'
. "$PSScriptRoot\TestKit.ps1"
$script:fails = 0
function Check([string]$Name, [bool]$Ok, [string]$Detail = '') { if ($Ok) { "  OK   $Name $Detail" } else { $script:fails++; "  FAIL $Name $Detail" } }
function Wait-Until([scriptblock]$Condition, [int]$TimeoutMs = 3000) {
    $sw = [Diagnostics.Stopwatch]::StartNew()
    while ($sw.ElapsedMilliseconds -lt $TimeoutMs) { if (& $Condition) { return $true }; Start-Sleep -Milliseconds 200 }
    [bool](& $Condition)
}
function Test-TrayRunning { [bool](Get-Process VTabsNotepad -ErrorAction SilentlyContinue) }
# Come è disposta la finestra: isole visibili, editor e testo, barra di scorrimento verticale, pulsanti della finestra nostri
function Get-Layout([int64]$Hwnd) {
    $w = Get-WinRect $Hwnd
    $place = { param($r) if ($r) { '{0},{1} {2}x{3}' -f ($r.X - $w.Left), ($r.Y - $w.Top), $r.W, $r.H } else { 'nessuno' } }
    $menu = Get-MenuBarRect $Hwnd
    $editor = Get-EditorSurface $Hwnd
    $bar = Get-VScrollBar $Hwnd
    $islands = @(Get-ChildWindows $Hwnd | Where-Object { $_.Visible -and $_.Class -like '*DesktopChildSiteBridge' } | ForEach-Object { & $place $_ } | Sort-Object)
    [pscustomobject]@{
        Column  = [bool](Get-PanelRect $Hwnd)
        MenuTop = $(if ($menu) { $menu.Y - $w.Top } else { -1 })
        Buttons = (Get-CaptionButtons $Hwnd) -ne 0
        Text    = 'isole {0}; editor {1}, testo {2}; barra {3}-{4}' -f ($islands -join ' '), (& $place $editor.Container), (& $place $editor.Surface),
            $(if ($bar) { $bar.Top - $w.Top }), $(if ($bar) { $bar.Bottom - $w.Top })
    }
}

$devNoUia = Join-Path $NpxData 'dev-nouia.txt'
$h = 0
$isolated = $false
$userWindows = @(Get-NpWindows).Count
try {
    Use-BuildTray
    if ($userWindows -lt 1) { throw 'Il Blocco note non è aperto.' }
    if (-not (Test-TrayRunning)) { throw 'VTabsNotepad non è in esecuzione.' }
    if ((Get-IniSectionValue 'VerticalTabs' 'Enabled') -eq '0') { throw 'Schede verticali spente: questa prova le vuole accese.' }
    Enter-ReopenIsolation
    $isolated = $true
    $h = New-TestWindow -Files 2
    $long = Join-Path $NpxTestDir "${NpxTestPrefix}lungo.txt" # (con la barra di scorrimento verticale)
    Set-Content -LiteralPath $long -Encoding UTF8 -Value (1..400 | ForEach-Object { "Riga di prova $_" })
    Open-FileInWindow $h $long
    Start-Sleep -Milliseconds 1500
    $with = Get-Layout $h
    Check 'con la mod: colonna, e barra dei menu nella riga del titolo' ($with.Column -and $with.Buttons -and $with.MenuTop -ge 0 -and $with.MenuTop -lt 10) "(barra dei menu a $($with.MenuTop) px)"
    if ($NoUia) { [IO.File]::WriteAllText($devNoUia, '') }
    $native = $null
    foreach ($minimized in $false, $true) {
        "== finestra $(if ($minimized) { 'ridotta a icona' } else { 'aperta' })"
        & $NpxExe --exit
        Check 'con "Esci" la mod esce dal processo' (Wait-Until { -not (Test-TrayRunning) -and @(Get-LoadedMods).Count -eq 0 } 30000)
        Start-Sleep -Milliseconds 800
        $without = Get-Layout $h
        Check '  e la finestra torna quella del Blocco note' (-not $without.Column -and -not $without.Buttons -and $without.MenuTop -gt 30 -and (-not $native -or $without.Text -eq $native)) "(barra dei menu a $($without.MenuTop) px)"
        $native = $without.Text
        if ($minimized) { [void][NpxKit]::ShowWindow([IntPtr]$h, 7); Start-Sleep -Milliseconds 800 } # SW_SHOWMINNOACTIVE
        $since = Get-Date
        Start-Process -FilePath $NpxExe -WorkingDirectory $env:USERPROFILE
        if ($minimized) {
            Check 'la tray riparte, la mod entra' (Wait-Until { @(Get-LoadedMods).Count -gt 0 } 20000)
            Start-Sleep -Seconds 4
            [void][NpxKit]::ShowWindow([IntPtr]$h, 4) # SW_SHOWNOACTIVATE
        }
        $clock = [Diagnostics.Stopwatch]::StartNew()
        $back = Wait-Until { (Get-Layout $h).Text -eq $with.Text } 20000
        Check "$(if ($minimized) { 'riaperta la finestra' } else { 'la tray riparte' }): ogni cosa al posto di prima" $back ('(dopo {0:N1} s)' -f $clock.Elapsed.TotalSeconds)
        if (-not $back) { "       prima: $($with.Text)"; "       ora:   $((Get-Layout $h).Text)" }
        Start-Sleep -Milliseconds 800
        $log = @(Get-ModLog 2000 '' $since)
        $byLayout = @($log -match 'barra delle schede trovata con il layout').Count
        if ($NoUia) { Check 'barra delle schede trovata con il layout' ($byLayout -ge 1) }
        else { Check 'schede e barra dei menu trovate con UI Automation' ($byLayout -eq 0 -and @($log -match 'Barra dei menu del Blocco note trovata').Count -ge 1) }
        Check 'nessun errore della mod' (-not ($log -match 'errore|Eccezione'))
    }
}
catch { Check 'prova completa' $false "($($_.Exception.Message), riga $($_.InvocationInfo.ScriptLineNumber))" }
finally {
    Remove-Item -LiteralPath $devNoUia -ErrorAction SilentlyContinue
    if (-not (Test-TrayRunning)) { Start-Process -FilePath $NpxExe -WorkingDirectory $env:USERPROFILE; Start-Sleep -Seconds 3 }
    if ($h) { try { Close-TestWindow -RemoveFiles } catch { Check 'finestra di prova chiusa' $false "($($_.Exception.Message))" } }
    if ($isolated) { Start-Sleep -Milliseconds 800; Exit-ReopenIsolation }
    Start-UserTray
    Check 'finestre dell''utente invariate' (@(Get-NpWindows).Count -eq $userWindows)
    "errori: $script:fails"
}
