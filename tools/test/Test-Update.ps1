<#
.SYNOPSIS
    Controllo degli aggiornamenti: prova dal vivo. Questo script è identico in VTabsExplorer e VTabsNotepad.

.DESCRIPTION
    Compila un installer di prova (altro nome e altro AppId: non tocca una copia installata davvero), installa l'app in una
    cartella temporanea, le abbassa il numero di versione e la fa aggiornare da un server su 127.0.0.1. L'indirizzo lo dice
    dev-update.txt, nella cartella dei dati; l'update.txt di prova è firmato con la chiave vera e non vale fuori da lì.
    Serve la chiave di firma (tools\New-UpdateFile.ps1), quindi la può eseguire solo chi pubblica.
    Controlla che:
    1. con una versione nuova compaia la finestra, davanti ma senza prendere la tastiera, coi testi giusti; "Più tardi" lasci la
       voce nel menu, che la riapre; al riavvio lo richieda; "Esci" la chiuda;
    2. con la stessa versione o una più vecchia non compaia niente;
    3. un update.txt senza firma valida, di un'altra app, non di prova, troppo lungo o assente non proponga niente;
    4. un installer alterato, tagliato, più lungo, assente o bloccato dall'antivirus non si esegua, e la finestra dica che non è riuscito;
    5. senza rete, o con un server lento, l'app funzioni come sempre e ci riprovi; annullare e uscire non aspettino la rete;
    6. con l'opzione spenta non parta nessuna richiesta; accendendola si controlli subito;
    7. ci sia una finestra di aggiornamento alla volta fra le due app, e non sopra un programma a schermo intero;
    8. "Aggiorna ora" installi e riavvii l'app: stesse impostazioni, stessi dati, stesso avvio con Windows, stesse finestre
       aperte, con la mod di nuovo dentro;
    9. se l'installazione non riesce (file occupati, tray lenta a chiudersi) non cambi niente e riparta la versione di prima, che lo
       dice e non insiste;
    10. una copia compilata dai sorgenti non controlli niente.
    L'app di prova usa i dati veri dell'utente: alla fine devono essere quelli di prima. La sua tray resta ferma durante la prova
    e poi riparte; l'elenco delle finestre chiuse, che contiene nomi di cartelle, non viene mai letto.
#>
param([string[]] $Only) # solo alcune sezioni, per numero (es. -Only 1,8)
$ErrorActionPreference = 'Stop'
$Only = @($Only -split ',' | Where-Object { $_ }) # (con powershell -File "1,8" arriva come un testo solo)
if ($Only | Where-Object { $_ -notin 1..10 }) { throw 'Le sezioni vanno da 1 a 10.' }

$repo = Split-Path (Split-Path $PSScriptRoot -Parent) -Parent
$iss = (Get-ChildItem (Join-Path $repo 'installer\*.iss') | Select-Object -First 1).FullName
$issText = [IO.File]::ReadAllText($iss)
$app = [regex]::Match($issText, '#define AppShortName "([^"]+)"').Groups[1].Value
$version = [regex]::Match($issText, '#define AppVersion "([^"]+)"').Groups[1].Value
$title = [regex]::Match($issText, '#define AppName "([^"]+)"').Groups[1].Value
$trayMutex = [regex]::Match($issText, '#define AppMutex "([^"]+)"').Groups[1].Value
$explorer = $app -eq 'VTabsExplorer'
$trayClass = if ($explorer) { 'VTabsExplorer.Tray' } else { 'VTabsNotepad.Launcher' }
$logPath = Join-Path $env:LOCALAPPDATA "$app\logs\$(if ($explorer) { 'vtabsexplorer.log' } else { 'launcher.log' })"
$idUpdate, $idCheck = if ($explorer) { 114, 115 } else { 110, 111 } # MenuId in main.cpp
$host_ = if ($explorer) { @{ Process = 'explorer'; Window = 'CabinetWClass' } } else { @{ Process = 'Notepad'; Window = 'Notepad' } }
$data = Join-Path $env:LOCALAPPDATA $app
$ini = Join-Path $data 'settings.ini'
$devFile = Join-Path $data 'dev-update.txt'
$runKey = 'HKCU:\Software\Microsoft\Windows\CurrentVersion\Run'
$buildExe = Join-Path $repo "build\bin\$app.exe"
$root = Join-Path $env:TEMP "vtabs-update-test\$app"
$dir = Join-Path $root 'app'
$exe = Join-Path $dir "$app.exe"
$modFile = Join-Path $dir "${app}Mod.dll"
$setupName = "$app-$version-setup.exe"
$testGuid = if ($explorer) { '7E1D6D0B-6B0C-4C52-9C0E-5C7B1D9E2A11' } else { '7E1D6D0B-6B0C-4C52-9C0E-5C7B1D9E2A12' }
$testTitle = "$title (update test)"
$uiItalian = [Globalization.CultureInfo]::CurrentUICulture.TwoLetterISOLanguageName -eq 'it' # come UiItalian() nelle app
function Text([string]$English, [string]$Italian) { if ($uiItalian) { $Italian } else { $English } }

Add-Type -AssemblyName System.Windows.Forms, System.Drawing
if (-not ('VtUpdateServer' -as [type])) {
    Add-Type -TypeDefinition @'
using System;
using System.Collections.Generic;
using System.IO;
using System.Net;
using System.Net.Sockets;
using System.Runtime.InteropServices;
using System.Text;
using System.Threading;

// Server HTTP minimo su 127.0.0.1, con i guasti da provare.
public class VtUpdateServer {
  public volatile int HeadDelayMs, BytesPerSecond; // 0 = subito, senza limite
  public volatile int CutAt = -1;                  // chiude la connessione dopo tanti byte del corpo (il Content-Length resta quello intero)
  public readonly Dictionary<string, byte[]> Files = new Dictionary<string, byte[]>(); // gli altri nomi: 404
  readonly List<string> requests = new List<string>();
  readonly TcpListener listener;
  public readonly int Port;
  public VtUpdateServer(int port) {
    listener = new TcpListener(IPAddress.Loopback, port); listener.Start(); Port = ((IPEndPoint)listener.LocalEndpoint).Port;
    new Thread(Accept) { IsBackground = true }.Start();
  }
  public void Stop() { listener.Stop(); }
  public string[] Requests { get { lock (requests) return requests.ToArray(); } }
  void Accept() { for (;;) { TcpClient client; try { client = listener.AcceptTcpClient(); } catch { return; } new Thread(() => Serve(client)) { IsBackground = true }.Start(); } }
  void Serve(TcpClient client) {
    try { using (client) {
      var stream = client.GetStream(); var reader = new StreamReader(stream, Encoding.ASCII);
      string name = reader.ReadLine().Split(' ')[1].TrimStart('/'), agent = "", line;
      while (!string.IsNullOrEmpty(line = reader.ReadLine())) if (line.StartsWith("User-Agent:", StringComparison.OrdinalIgnoreCase)) agent = line.Substring(11).Trim();
      lock (requests) requests.Add(name + " " + agent);
      Thread.Sleep(HeadDelayMs);
      byte[] body; bool found = Files.TryGetValue(name, out body); if (!found) body = new byte[0];
      var head = Encoding.ASCII.GetBytes("HTTP/1.1 " + (found ? "200 OK" : "404 Not Found") + "\r\nContent-Length: " + body.Length + "\r\nConnection: close\r\n\r\n");
      stream.Write(head, 0, head.Length);
      int end = CutAt >= 0 ? Math.Min(CutAt, body.Length) : body.Length;
      for (int at = 0; at < end; ) {
        int size = Math.Min(BytesPerSecond > 0 ? Math.Max(1, BytesPerSecond / 10) : 65536, end - at);
        stream.Write(body, at, size); at += size; if (BytesPerSecond > 0) Thread.Sleep(100);
      }
    } } catch { }
  }
}

public static class VtUi {
  [StructLayout(LayoutKind.Sequential)] public struct RECT { public int Left, Top, Right, Bottom; }
  [StructLayout(LayoutKind.Sequential)] public struct POINT { public int X, Y; }
  [StructLayout(LayoutKind.Sequential)] struct GUITHREADINFO { public int cbSize, flags; public IntPtr active, focus, capture, menu, move, caret; public RECT caretRect; }
  [StructLayout(LayoutKind.Explicit, Size = 40)] struct INPUT { [FieldOffset(0)] public int type; } // tutto a zero: un evento del mouse che non fa niente (a 64 bit)
  [DllImport("user32.dll", CharSet = CharSet.Unicode)] static extern IntPtr FindWindowEx(IntPtr p, IntPtr a, string c, string n);
  [DllImport("user32.dll")] static extern uint GetWindowThreadProcessId(IntPtr h, out uint pid);
  [DllImport("user32.dll")] static extern bool IsWindowVisible(IntPtr h);
  [DllImport("user32.dll")] public static extern bool IsWindow(IntPtr h);
  [DllImport("user32.dll")] static extern bool PostMessage(IntPtr h, uint m, IntPtr w, IntPtr l);
  [DllImport("user32.dll")] static extern IntPtr SendMessageTimeout(IntPtr h, uint m, IntPtr w, IntPtr l, uint flags, uint ms, out IntPtr result);
  [DllImport("user32.dll", CharSet = CharSet.Unicode)] static extern IntPtr SendMessageTimeout(IntPtr h, uint m, IntPtr w, StringBuilder l, uint flags, uint ms, out IntPtr result);
  [DllImport("user32.dll", CharSet = CharSet.Unicode)] static extern int GetMenuString(IntPtr menu, uint item, StringBuilder text, int size, uint flags);
  [DllImport("user32.dll")] static extern uint GetMenuState(IntPtr menu, uint item, uint flags);
  [DllImport("user32.dll")] static extern IntPtr GetDlgItem(IntPtr h, int id);
  [DllImport("user32.dll", CharSet = CharSet.Unicode)] static extern int GetClassName(IntPtr h, StringBuilder s, int size);
  [DllImport("user32.dll")] static extern bool GetGUIThreadInfo(uint thread, ref GUITHREADINFO info);
  [DllImport("user32.dll")] static extern IntPtr WindowFromPoint(POINT p);
  [DllImport("user32.dll")] static extern IntPtr GetAncestor(IntPtr h, uint flags);
  [DllImport("user32.dll")] public static extern bool GetWindowRect(IntPtr h, out RECT r);
  [DllImport("user32.dll")] public static extern IntPtr GetForegroundWindow();
  [DllImport("user32.dll")] static extern bool SetForegroundWindow(IntPtr h);
  [DllImport("user32.dll")] static extern uint SendInput(uint count, INPUT[] inputs, int size);
  [DllImport("shell32.dll")] public static extern int SHQueryUserNotificationState(out int state);

  public static string TextOf(IntPtr h) { var s = new StringBuilder(1024); IntPtr r; SendMessageTimeout(h, 0x0D, new IntPtr(s.Capacity), s, 2, 2000, out r); return s.ToString(); }
  static uint Pid(IntPtr h) { uint pid; GetWindowThreadProcessId(h, out pid); return pid; }
  public static int CountWindows(string windowClass) { int n = 0; for (var h = FindWindowEx(IntPtr.Zero, IntPtr.Zero, windowClass, null); h != IntPtr.Zero; h = FindWindowEx(IntPtr.Zero, h, windowClass, null)) if (IsWindowVisible(h)) n++; return n; }
  public static IntPtr Tray(string trayClass) { return FindWindowEx(IntPtr.Zero, IntPtr.Zero, trayClass, null); }

  // La finestra di aggiornamento della tray, zero se non c'è.
  public static IntPtr Dialog(string trayClass) {
    var tray = Tray(trayClass); if (tray == IntPtr.Zero) return IntPtr.Zero;
    for (var h = FindWindowEx(IntPtr.Zero, IntPtr.Zero, "#32770", null); h != IntPtr.Zero; h = FindWindowEx(IntPtr.Zero, h, "#32770", null))
      if (Pid(h) == Pid(tray) && IsWindowVisible(h)) return h;
    return IntPtr.Zero;
  }
  // Un controllo della finestra; vuoto se non si vede. (100 titolo, 101 testo, 103 novità, 104 link, 1 e 2 i pulsanti)
  public static string Part(IntPtr dialog, int id) { var h = GetDlgItem(dialog, id); return h != IntPtr.Zero && IsWindowVisible(h) ? TextOf(h) : ""; }
  public static string Focused(IntPtr dialog) {
    uint pid; var info = new GUITHREADINFO(); info.cbSize = Marshal.SizeOf(typeof(GUITHREADINFO));
    return GetGUIThreadInfo(GetWindowThreadProcessId(dialog, out pid), ref info) && info.focus != IntPtr.Zero ? TextOf(info.focus) : "";
  }
  public static bool OnTop(IntPtr h) { RECT r; GetWindowRect(h, out r); return GetAncestor(WindowFromPoint(new POINT { X = (r.Left + r.Right) / 2, Y = (r.Top + r.Bottom) / 2 }), 2) == h; }
  // Classe e processo, mai il titolo
  public static string Describe(IntPtr h) {
    if (h == IntPtr.Zero) return "niente";
    var s = new StringBuilder(256); GetClassName(h, s, s.Capacity);
    try { return s + " di " + System.Diagnostics.Process.GetProcessById((int)Pid(h)).ProcessName + (IsWindowVisible(h) ? "" : ", nascosta"); } catch { return s.ToString(); }
  }
  public static void Click(IntPtr dialog, int id) { IntPtr r; SendMessageTimeout(GetDlgItem(dialog, id), 0xF5, IntPtr.Zero, IntPtr.Zero, 2, 5000, out r); } // BM_CLICK
  public static void Post(IntPtr h, uint message, int w) { PostMessage(h, message, new IntPtr(w), IntPtr.Zero); }

  // Windows dà il primo piano solo a chi ha appena ricevuto o mandato un input: prima un evento del mouse vuoto, che non muove niente.
  public static bool Activate(IntPtr h) {
    if (GetForegroundWindow() == h) return true;
    SendInput(1, new INPUT[1], Marshal.SizeOf(typeof(INPUT))); SetForegroundWindow(h);
    Thread.Sleep(100); return GetForegroundWindow() == h;
  }

  // Apre il menu della tray, legge solo le voci indicate (testo, "+" davanti se spuntata; null se non c'è) e lo richiude.
  public static string[] Menu(string trayClass, int x, int y, int[] ids) {
    var tray = Tray(trayClass); IntPtr popup = IntPtr.Zero;
    PostMessage(tray, 0x8001, new IntPtr((y << 16) | (x & 0xFFFF)), new IntPtr(0x7B)); // WM_TRAY con WM_CONTEXTMENU
    for (int i = 0; i < 100 && popup == IntPtr.Zero; i++) { Thread.Sleep(30); popup = Popup(Pid(tray)); }
    if (popup == IntPtr.Zero) throw new Exception("il menu della tray non si è aperto");
    IntPtr menu; SendMessageTimeout(popup, 0x1E1, IntPtr.Zero, IntPtr.Zero, 2, 2000, out menu); // MN_GETHMENU
    var rows = new string[ids.Length];
    for (int i = 0; i < ids.Length; i++) {
      uint state = GetMenuState(menu, (uint)ids[i], 0); if (state == 0xFFFFFFFF) continue;
      var s = new StringBuilder(256); GetMenuString(menu, (uint)ids[i], s, s.Capacity, 0); rows[i] = ((state & 8) != 0 ? "+" : "") + s;
    }
    PostMessage(tray, 0x1F, IntPtr.Zero, IntPtr.Zero); // WM_CANCELMODE
    for (int i = 0; i < 100 && Popup(Pid(tray)) != IntPtr.Zero; i++) Thread.Sleep(30);
    return rows;
  }
  static IntPtr Popup(uint pid) { for (var h = FindWindowEx(IntPtr.Zero, IntPtr.Zero, "#32768", null); h != IntPtr.Zero; h = FindWindowEx(IntPtr.Zero, h, "#32768", null)) if (Pid(h) == pid && IsWindowVisible(h)) return h; return IntPtr.Zero; }
}
'@
}

$results = [System.Collections.Generic.List[object]]::new()
function Check([string]$Name, [bool]$Ok, [string]$Detail = '') {
    $results.Add([pscustomobject]@{ Test = $Name; Ok = $Ok })
    Write-Host ('{0} {1}{2}' -f $(if ($Ok) { '[OK]  ' } else { '[FAIL]' }), $Name, $(if ($Detail) { "  ($Detail)" } else { '' }))
}
function Test-Section([string]$Number) { -not $Only.Count -or $Only -contains $Number }
function Wait-Until([scriptblock]$Condition, [int]$TimeoutMs = 8000) {
    $clock = [Diagnostics.Stopwatch]::StartNew()
    while ($clock.ElapsedMilliseconds -lt $TimeoutMs) { if (& $Condition) { return $true }; Start-Sleep -Milliseconds 100 }
    [bool](& $Condition)
}

# ---- L'app di prova
function Get-Apps { @(Get-Process $app -ErrorAction SilentlyContinue) }
function Start-App([string]$Path = $exe) {
    $script:logFrom = if (Test-Path $logPath) { (Get-Item $logPath).Length } else { 0 }
    Start-Process -FilePath $Path -WorkingDirectory $env:USERPROFILE
    if (-not (Wait-Until { [VtUi]::Tray($trayClass) -ne [IntPtr]::Zero })) { throw 'la tray di prova non è partita' }
}
# Torna in quanti millisecondi si è chiusa. La mod resta accesa nelle finestre aperte: "Esci" la prova la sezione 8.
function Stop-App {
    $clock = [Diagnostics.Stopwatch]::StartNew()
    if (Get-Apps) { & (Get-Apps)[0].Path --exit --keep-mods }
    if (-not (Wait-Until { -not (Get-Apps) } 60000)) { throw 'la tray non si è chiusa' }
    $clock.ElapsedMilliseconds
}
# Il registro dell'app da quando è partita: solo le righe degli aggiornamenti
function Get-Log {
    $read = {
        param($File, $From)
        $stream = [IO.File]::Open($File, 'Open', 'Read', 'ReadWrite, Delete')
        try { [void]$stream.Seek($From, 'Begin'); (New-Object IO.StreamReader $stream, ([Text.Encoding]::UTF8)).ReadToEnd() } finally { $stream.Dispose() }
    }
    # (se intanto il registro è ruotato, l'inizio è in .old)
    $text = if ((Get-Item $logPath).Length -ge $script:logFrom) { & $read $logPath $script:logFrom }
    else { (& $read "$logPath.old" $script:logFrom) + (& $read $logPath 0) }
    @($text -split "`r?`n" | Where-Object { $_ -match 'Aggiornamenti: ' } | ForEach-Object { $_ -replace '^.*Aggiornamenti: ', '' })
}
function Wait-Log([string]$Pattern, [int]$TimeoutMs = 8000) { Wait-Until { (Get-Log) -match $Pattern } $TimeoutMs }
function Get-Dialog { [VtUi]::Dialog($trayClass) }
function Wait-Dialog([int]$TimeoutMs = 8000) { [void](Wait-Until { (Get-Dialog) -ne [IntPtr]::Zero } $TimeoutMs); Get-Dialog }
function Wait-NoDialog([int]$TimeoutMs = 5000) { Wait-Until { (Get-Dialog) -eq [IntPtr]::Zero } $TimeoutMs }
function Get-Heading { [VtUi]::Part((Get-Dialog), 100) }
function Wait-Heading([string]$Text, [int]$TimeoutMs = 15000) { Wait-Until { (Get-Heading) -eq $Text } $TimeoutMs }
# Preme il pulsante che ha quel testo. (A una finestra non attiva BM_CLICK può non arrivare: lo dice la documentazione.)
function Push([string]$Name) {
    $dialog = Get-Dialog
    $id = 1, 2 | Where-Object { [VtUi]::Part($dialog, $_) -eq $Name }
    if (-not $id) { throw "nella finestra manca il pulsante '$Name'" }
    if (-not (Wait-Until { [VtUi]::Activate($dialog) } 3000)) { throw "la finestra non si attiva; davanti c'è $([VtUi]::Describe([VtUi]::GetForegroundWindow()))" }
    [VtUi]::Click($dialog, $id)
}
$askHeading = Text "Version $version is available" "È disponibile la versione $version"
$downloadHeading = (Text "Downloading version $version" "Scarico la versione $version") + [char]0x2026
$failedHeading = Text "The update didn't work" 'Aggiornamento non riuscito'
$now = Text 'Update now' 'Aggiorna ora'
$later = Text 'Later' 'Più tardi'
$cancel = Text 'Cancel' 'Annulla'
$updateRow = (Text "Update to version $version" "Aggiorna alla versione $version") + [char]0x2026
$checkRow = Text 'Check for updates at startup' "Controlla gli aggiornamenti all'avvio"
# (la voce dell'aggiornamento, quella dell'opzione); non legge altro del menu
function Get-Menu { $area = [Windows.Forms.Screen]::PrimaryScreen.WorkingArea; [VtUi]::Menu($trayClass, $area.Right - 400, $area.Bottom - 60, @($idUpdate, $idCheck)) }
function Send-Command([int]$Id) { [VtUi]::Post([VtUi]::Tray($trayClass), 0x111, $Id) }

# ---- Il server
$server = $null
function Start-Server([int]$Port = 0) { $script:server = New-Object VtUpdateServer $Port; Set-Files $script:updateFile $script:setupBytes }
function Set-Files([byte[]]$UpdateFile, [byte[]]$SetupFile) {
    $server.HeadDelayMs = 0; $server.BytesPerSecond = 0; $server.CutAt = -1
    $server.Files.Clear()
    if ($UpdateFile) { $server.Files['update.txt'] = $UpdateFile }
    if ($SetupFile) { $server.Files[$setupName] = $SetupFile }
}
function Set-Dev([int]$DelayMs = 300, [int]$RetryMs = 1500) {
    [IO.File]::WriteAllText($devFile, "[Update]`r`nPort=$($server.Port)`r`nDelayMs=$DelayMs`r`nRetryMs=$RetryMs`r`n", [Text.Encoding]::ASCII)
}
function New-UpdateBytes([hashtable]$Options = @{}) {
    $out = Join-Path $root 'update.txt'
    $arguments = @{ NotesEn = 'a test, nothing really changes.'; NotesIt = 'è una prova, non cambia niente.'; Setup = $testSetup; Test = $true; OutFile = $out }
    foreach ($key in $Options.Keys) { $arguments[$key] = $Options[$key] }
    & (Join-Path $repo 'tools\New-UpdateFile.ps1') @arguments | Out-Null
    [IO.File]::ReadAllBytes($out)
}

# ---- Installazione di prova
# Il numero di versione di un eseguibile (VS_FIXEDFILEINFO), da leggere e da cambiare
function Get-ExeVersion([string]$Path) { $v = (Get-Item -LiteralPath $Path).VersionInfo; '{0}.{1}.{2}' -f $v.ProductMajorPart, $v.ProductMinorPart, $v.ProductBuildPart }
function Set-ExeVersion([string]$Path, [int]$Major, [int]$Minor, [int]$Build) {
    $bytes = [IO.File]::ReadAllBytes($Path)
    $latin = [Text.Encoding]::GetEncoding(28591)
    $mark = $latin.GetString([byte[]](0xBD, 0x04, 0xEF, 0xFE, 0x00, 0x00, 0x01, 0x00))
    $text = $latin.GetString($bytes)
    $at = $text.IndexOf($mark, [StringComparison]::Ordinal)
    if ($at -lt 0 -or $text.IndexOf($mark, $at + 1, [StringComparison]::Ordinal) -ge 0) { throw 'numero di versione non trovato nell''eseguibile' }
    foreach ($offset in 8, 16) { # versione del file, poi del prodotto
        [BitConverter]::GetBytes([uint32](($Major -shl 16) -bor $Minor)).CopyTo($bytes, $at + $offset)
        [BitConverter]::GetBytes([uint32]($Build -shl 16)).CopyTo($bytes, $at + $offset + 4)
    }
    [IO.File]::WriteAllBytes($Path, $bytes)
}
function Install-Old {
    $p = Start-Process $testSetup -ArgumentList '/VERYSILENT', '/SUPPRESSMSGBOXES', '/NORESTART', "/DIR=`"$dir`"", "/LOG=`"$root\install.log`"" -PassThru -Wait
    if ($p.ExitCode -ne 0 -or -not (Test-Path (Join-Path $dir 'unins000.exe'))) { throw "installazione di prova non riuscita ($($p.ExitCode))" }
    Set-ExeVersion $exe 1 0 0
    (Get-Item -LiteralPath $modFile).LastWriteTimeUtc = '2020-01-01' # la mod di un'altra versione: la data fa parte della sua copia in runtime
    # L'installazione a mano scrive le caselle scelte e l'avvio con Windows: si rimette tutto com'era (col controllo acceso)
    if ($iniBefore) { [IO.File]::WriteAllText($ini, ([Text.Encoding]::Default.GetString($iniBefore) -replace '(?m)^CheckAtStartup=0', 'CheckAtStartup=1'), [Text.Encoding]::Default) }
    Restore-Run
}
function Get-Run { (Get-ItemProperty $runKey -Name $app -ErrorAction SilentlyContinue).$app }
function Restore-Run { if ($null -ne $runBefore) { Set-ItemProperty $runKey -Name $app -Value $runBefore } else { Remove-ItemProperty $runKey -Name $app -ErrorAction SilentlyContinue } }
# Impronta dei dati dell'app (mai il contenuto)
function Get-DataState { foreach ($file in Get-ChildItem -LiteralPath $data -File | Where-Object { $_.Name -notin 'dev-update.txt', 'tray-exited.txt' } | Sort-Object Name) { "$($file.Name) $((Get-FileHash -LiteralPath $file.FullName).Hash)" } }
# Le mod caricate nelle finestre: il nome della loro cartella in runtime, che dipende dal file da cui vengono (PrepareModDll)
function Get-LoadedMods { @(Get-Process $host_.Process -ErrorAction SilentlyContinue | ForEach-Object { try { $_.Modules } catch {} } | Where-Object { $_.ModuleName -eq "${app}Mod.dll" } | ForEach-Object { Split-Path (Split-Path $_.FileName) -Leaf } | Sort-Object -Unique) }
function Get-ModStamp([string]$Path) { $file = Get-Item -LiteralPath $Path; '{0:X16}-{1:X}' -f $file.LastWriteTimeUtc.ToFileTimeUtc(), $file.Length }
function Test-OnlyMod([string]$Stamp) { $loaded = @(Get-LoadedMods); $loaded.Count -eq 1 -and $loaded[0] -eq $Stamp }
# Il segnale di "Esci": la tray che parte lo toglie quando nelle finestre non c'è più la mod di un'altra versione
function Test-ModsOff { Test-Path (Join-Path $data 'tray-exited.txt') }
function Get-Installed { (Get-FileHash -LiteralPath $exe, $modFile).Hash -join ' ' }
function Test-Restarted([string]$Argument) { [bool]((Get-CimInstance Win32_Process -Filter "Name='$app.exe'").CommandLine -match $Argument) }
function Get-Downloads { @(Get-ChildItem -LiteralPath (Join-Path $data 'update') -File -ErrorAction SilentlyContinue).Count }
function Test-SetupRunning { [bool](Get-Process -Name ([IO.Path]::GetFileNameWithoutExtension($setupName)) -ErrorAction SilentlyContinue) }

Set-Location $env:USERPROFILE; [Environment]::CurrentDirectory = $env:USERPROFILE # (la eredita l'app che si avvia da qui)
$iscc = Join-Path $env:LOCALAPPDATA 'Programs\Inno Setup 6\ISCC.exe'
if (-not (Test-Path $iscc)) { throw 'Manca Inno Setup 6.' }
if ((Get-ExeVersion $buildExe) -ne $version) { throw "La build è la $(Get-ExeVersion $buildExe), l'installer la $version`: prima build.ps1." }
if (Test-Path $devFile) { throw "C'è già $devFile`: un'altra prova in corso?" }
if (Test-Path $root) { Remove-Item -LiteralPath $root -Recurse -Force }
New-Item -ItemType Directory -Force $root | Out-Null

$userTray = (Get-Apps | Select-Object -First 1).Path
$iniBefore = if (Test-Path $ini) { [IO.File]::ReadAllBytes($ini) }
$runBefore = Get-Run
$windowsBefore = [VtUi]::CountWindows($host_.Window)
# (una tray appena partita ci mette qualche secondo a portare la mod nelle finestre)
$modBefore = $userTray -and $windowsBefore -and (Wait-Until { @(Get-LoadedMods).Count -gt 0 } 20000)
"$app $version; finestre aperte: $windowsBefore; mod caricata: $([bool]$modBefore)"
if (-not $modBefore) { '[salto] i controlli sulla mod nelle finestre: serve l''app in funzione, con una finestra aperta' }
$fullScreen = $null
$mutex = $null
$uninstallKey = "HKCU:\Software\Microsoft\Windows\CurrentVersion\Uninstall\{$testGuid}_is1"
try {
    [void](Stop-App)
    $stateBefore = Get-DataState
    & $iscc /Q "/DAppGuid=$testGuid" "/DAppName=$testTitle" /DUpdateWait=8000 "/O$root" $iss # (quella vera aspetta due minuti)
    if ($LASTEXITCODE -ne 0) { throw 'installer di prova non compilato' }
    $testSetup = Join-Path $root $setupName
    $setupBytes = [IO.File]::ReadAllBytes($testSetup)
    $updateFile = New-UpdateBytes
    Install-Old
    $oldExe = [IO.File]::ReadAllBytes($exe)
    Start-Server
    Set-Dev

    if (Test-Section 1) {
        "`n1. Versione nuova"
        $foreground = [VtUi]::GetForegroundWindow()
        Start-App
        $dialog = Wait-Dialog
        Check 'la finestra compare' ($dialog -ne [IntPtr]::Zero)
        Start-Sleep -Milliseconds 400
        if ($foreground -ne [IntPtr]::Zero) { Check 'la tastiera resta dov''era' ([VtUi]::GetForegroundWindow() -eq $foreground) }
        Check 'è davanti alle altre finestre' ([VtUi]::OnTop($dialog))
        Check 'titolo: nome dell''app' ([VtUi]::TextOf($dialog) -eq $title) ([VtUi]::TextOf($dialog))
        Check 'testi' ((Get-Heading) -eq $askHeading -and [VtUi]::Part($dialog, 101) -eq (Text 'You have version 1.0.0. Your open windows stay open.' 'Ora hai la 1.0.0. Le finestre aperte restano aperte.') -and
            [VtUi]::Part($dialog, 103) -eq (Text "What's new: a test, nothing really changes." 'Novità: è una prova, non cambia niente.')) (Get-Heading)
        Check 'pulsanti e collegamento' ([VtUi]::Part($dialog, 1) -eq $now -and [VtUi]::Part($dialog, 2) -eq $later -and [VtUi]::Part($dialog, 104) -match 'a>$') "$([VtUi]::Part($dialog, 1)) / $([VtUi]::Part($dialog, 2))"
        Check 'una sola richiesta, solo nome e versione dell''app' (@($server.Requests).Count -eq 1 -and $server.Requests[0] -eq "update.txt $app/1.0.0") ($server.Requests -join '; ')
        Push $later
        Check '"Più tardi" chiude la finestra, l''app resta' ((Wait-NoDialog) -and (Get-Apps).Count -eq 1)
        $rows = Get-Menu
        Check 'in cima al menu c''è l''aggiornamento' ($rows[0] -eq $updateRow) $rows[0]
        Check 'nel menu c''è l''opzione, accesa' ($rows[1] -eq "+$checkRow") $rows[1]
        Send-Command $idUpdate
        $dialog = Wait-Dialog
        Check 'la voce del menu riapre la finestra' ((Get-Heading) -eq $askHeading)
        Check 'nella finestra la tastiera sta su "Aggiorna ora"' (Wait-Until { [VtUi]::Activate($dialog) -and [VtUi]::Focused($dialog) -eq $now } 3000) "$([VtUi]::Focused($dialog)); davanti: $([VtUi]::Describe([VtUi]::GetForegroundWindow()))"
        Send-Command $idUpdate # con la finestra già aperta: resta una, e non torna dopo averla chiusa
        Start-Sleep -Milliseconds 300
        [VtUi]::Post($dialog, 0x10, 0) # la X
        Check 'la X la chiude, e non torna' ((Wait-NoDialog) -and -not (Wait-Until { (Get-Dialog) -ne [IntPtr]::Zero } 1500))
        [void](Stop-App); Start-App
        Check 'al riavvio lo richiede' ((Wait-Dialog) -ne [IntPtr]::Zero)
        $ms = Stop-App
        Check '"Esci" chiude anche la finestra' ($ms -lt 4000) "$ms ms"
    }

    if (Test-Section 2) {
        "`n2. Stessa versione, o più vecchia"
        foreach ($case in @('1.0.0', 'la stessa'), @('0.9.12', 'una più vecchia')) {
            Set-Files (New-UpdateBytes @{ Version = $case[0] }) $setupBytes
            Start-App
            $told = Wait-Log "^ultima versione $([regex]::Escape($case[0])), in uso 1\.0\.0\.$"
            Start-Sleep -Milliseconds 700
            Check "$($case[1]): nessuna finestra, niente nel menu" ($told -and (Get-Dialog) -eq [IntPtr]::Zero -and $null -eq (Get-Menu)[0]) ((Get-Log) -join ' | ')
            [void](Stop-App)
        }
        Set-Files (New-UpdateBytes @{ Version = '1.0.10' }) $setupBytes
        Start-App
        Check '1.0.10 è più nuova di 1.0.0' ((Wait-Dialog) -ne [IntPtr]::Zero) (Get-Heading)
        [void](Stop-App)
    }

    if (Test-Section 3) {
        "`n3. update.txt da scartare"
        $forged = [Text.Encoding]::UTF8.GetString($updateFile)
        $cases = @(
            @('un carattere cambiato', [Text.Encoding]::UTF8.GetBytes($forged.Replace('nothing', 'nothinG')), 'firma non valida'),
            @('senza firma', [Text.Encoding]::UTF8.GetBytes(($forged -split 'signature ')[0]), 'non è un update.txt'),
            @('firma vuota', [Text.Encoding]::UTF8.GetBytes(($forged -split 'signature ')[0] + "signature `n"), 'firma non valida'),
            @('righe aggiunte dopo la firma', [Text.Encoding]::UTF8.GetBytes($forged + "version 9.9.9`n"), 'firma non valida'),
            @('di un''altra app', (New-UpdateBytes @{ App = 'VTabsOther' }), 'altra app'),
            @('vero, non di prova', (New-UpdateBytes @{ Test = $false; Version = '0.0.1' }), 'altra app'), # (0.0.1: non servirebbe a nessuno)
            @('una pagina web', [Text.Encoding]::ASCII.GetBytes('<html><body>Sign in to the network</body></html>'), 'non è un update.txt'),
            @('troppo lungo', (New-Object byte[] 20000), 'non riuscito \(223\)'),
            @('assente (404)', $null, 'non ha update.txt')
        )
        foreach ($case in $cases) {
            Set-Files $case[1] $setupBytes
            Start-App
            $told = Wait-Log $case[2]
            Start-Sleep -Milliseconds 500
            Check "$($case[0]): scartato, nessuna finestra" ($told -and (Get-Dialog) -eq [IntPtr]::Zero -and (Get-Apps).Count -eq 1) (Get-Log | Select-Object -Last 1)
            [void](Stop-App)
        }
    }

    if (Test-Section 4) {
        "`n4. Installer da non eseguire"
        $altered = $setupBytes.Clone(); $altered[$altered.Length - 5000] = $altered[$altered.Length - 5000] -bxor 1
        $longer = New-Object byte[] ($setupBytes.Length + 100); $setupBytes.CopyTo($longer, 0)
        $cases = @(@('un byte cambiato', $altered, -1, 'non è quello firmato'), @('più lungo', $longer, -1, 'non è quello firmato'),
            @('connessione caduta a metà', $setupBytes, 1000000, 'scaricamento non riuscito'), @('assente (404)', $null, -1, 'scaricamento non riuscito \(404\)'))
        Set-Files $updateFile $setupBytes
        Start-App
        [void](Wait-Dialog)
        $first = $true
        foreach ($case in $cases) {
            Set-Files $updateFile $case[1]; $server.CutAt = $case[2]
            Push $(if ($first) { $now } else { Text 'Try again' 'Riprova' })
            $first = $false
            $told = Wait-Heading $failedHeading
            Check "$($case[0]): non si esegue, e lo dice" ($told -and @(Get-Log)[-1] -match $case[3] -and -not (Test-SetupRunning) -and (Get-Downloads) -eq 0) "$([VtUi]::Part((Get-Dialog), 101))"
        }
        # Come con un antivirus che lo blocca: scritto, ma poi non si può leggere
        $folder = Join-Path $data 'update'
        New-Item -ItemType Directory -Force $folder | Out-Null
        & icacls.exe $folder /deny "${env:USERNAME}:(OI)(IO)(RD)" | Out-Null
        try {
            Set-Files $updateFile $setupBytes
            Push (Text 'Try again' 'Riprova')
            $told = Wait-Heading $failedHeading
            Check 'bloccato dall''antivirus: non si esegue, e dice perché' ($told -and @(Get-Log)[-1] -match 'non leggibile \(5\)' -and [VtUi]::Part((Get-Dialog), 101) -match 'antivirus' -and (Get-Downloads) -eq 0) "$([VtUi]::Part((Get-Dialog), 101))"
        }
        finally { Remove-Item -LiteralPath $folder -Recurse -Force -ErrorAction SilentlyContinue }
        Check 'c''è il collegamento per scaricarlo dal sito' ([VtUi]::Part((Get-Dialog), 104) -match (Text 'website' 'sito'))
        Check 'l''eseguibile è quello di prima' ([Convert]::ToBase64String([IO.File]::ReadAllBytes($exe)) -eq [Convert]::ToBase64String($oldExe))
        Push (Text 'Close' 'Chiudi')
        Check '"Chiudi" chiude, la voce resta nel menu' ((Wait-NoDialog) -and (Get-Menu)[0] -eq $updateRow)
        [void](Stop-App)
    }

    if (Test-Section 5) {
        "`n5. Rete assente o lenta"
        $port = $server.Port
        $server.Stop()
        Start-App
        $told = Wait-Log 'controllo non riuscito'
        Check 'senza rete nessuna finestra, l''app funziona' ($told -and (Get-Dialog) -eq [IntPtr]::Zero -and (Get-Menu)[1] -eq "+$checkRow") (Get-Log | Select-Object -Last 1)
        Start-Server $port
        Check 'quando la rete torna ci riprova' ((Wait-Dialog 10000) -ne [IntPtr]::Zero)
        [void](Stop-App)

        $server.HeadDelayMs = 6000
        Start-App
        [void](Wait-Until { @($server.Requests).Count -gt 0 })
        $clock = [Diagnostics.Stopwatch]::StartNew()
        $rows = Get-Menu
        Check 'mentre il server non risponde il menu si apre subito' ($clock.ElapsedMilliseconds -lt 1500 -and $rows[1] -eq "+$checkRow") "$($clock.ElapsedMilliseconds) ms"
        Check 'poi la finestra compare' ((Wait-Dialog 12000) -ne [IntPtr]::Zero)
        [void](Stop-App)
        $asked = @($server.Requests).Count
        Start-App
        [void](Wait-Until { @($server.Requests).Count -gt $asked })
        $ms = Stop-App
        Check '"Esci" non aspetta il server' ($ms -lt 2500) "$ms ms"

        Set-Files $updateFile $setupBytes; $server.BytesPerSecond = 400000
        Start-App
        [void](Wait-Dialog)
        Push $now
        $told = Wait-Heading $downloadHeading
        [void](Wait-Until { [VtUi]::Part((Get-Dialog), 101) -match '^[01][.,][1-9]' })
        Check 'lo scaricamento si vede' ($told -and [VtUi]::Part((Get-Dialog), 101) -match "^\d[.,]\d $(Text 'of' 'di') \d[.,]\d MB$") ([VtUi]::Part((Get-Dialog), 101))
        [VtUi]::Post((Get-Dialog), 0x111, 1) # un secondo Invio non fa niente
        Start-Sleep -Milliseconds 300
        Check 'un secondo Invio non annulla' ((Get-Heading) -eq $downloadHeading)
        $clock.Restart(); Push $cancel
        Check '"Annulla" torna subito alla domanda e non lascia file' ((Wait-Heading $askHeading 2000) -and (Get-Downloads) -eq 0) "$($clock.ElapsedMilliseconds) ms"
        Push $now; [void](Wait-Heading $downloadHeading); Start-Sleep -Milliseconds 500
        [VtUi]::Post((Get-Dialog), 0x10, 0)
        Check 'la X durante lo scaricamento chiude tutto, l''app resta' ((Wait-NoDialog 2000) -and (Get-Downloads) -eq 0 -and (Get-Apps).Count -eq 1 -and -not (Test-SetupRunning))
        Send-Command $idUpdate; [void](Wait-Dialog); Push $now; [void](Wait-Heading $downloadHeading); Start-Sleep -Milliseconds 500
        $ms = Stop-App
        Check '"Esci" durante lo scaricamento non aspetta' ($ms -lt 2500 -and (Get-Downloads) -eq 0) "$ms ms"
        Set-Files $updateFile $setupBytes
    }

    if (Test-Section 6) {
        "`n6. Opzione spenta"
        Start-App; [void](Wait-Dialog); Push $later; [void](Wait-NoDialog)
        Send-Command $idCheck
        Check 'la voce del menu la spegne' (Wait-Until { (Get-Menu)[1] -eq $checkRow }) ((Get-Menu)[1])
        [void](Stop-App)
        $asked = @($server.Requests).Count
        Start-App
        Start-Sleep -Seconds 4
        Check 'spenta: nessuna richiesta e nessuna finestra' (@($server.Requests).Count -eq $asked -and (Get-Dialog) -eq [IntPtr]::Zero -and $null -eq (Get-Menu)[0])
        Send-Command $idCheck
        Check 'accendendola controlla subito' ((Wait-Dialog) -ne [IntPtr]::Zero -and @($server.Requests).Count -eq $asked + 1)
        [void](Stop-App)
    }

    if (Test-Section 7) {
        "`n7. Una finestra alla volta, non sopra lo schermo intero"
        $mutex = New-Object Threading.Mutex $false, 'Local\VTabs.UpdatePrompt' # come se la mostrasse l'altra app
        if (-not $mutex.WaitOne(5000)) { throw 'l''altra app sta mostrando davvero la sua finestra' } # (se è in funzione, il mutex c'è già)
        Start-App
        $told = Wait-Log 'da proporre'
        Check 'finestra dell''altra app aperta: aspetta' ($told -and -not (Wait-Until { (Get-Dialog) -ne [IntPtr]::Zero } 3000) -and (Get-Menu)[0] -eq $updateRow)
        $mutex.ReleaseMutex(); $mutex.Dispose(); $mutex = $null
        Check 'chiusa quella, compare questa' ((Wait-Dialog 5000) -ne [IntPtr]::Zero)
        [void](Stop-App)

        $fullScreen = New-Object Windows.Forms.Form -Property @{ FormBorderStyle = 'None'; StartPosition = 'Manual'; Bounds = [Windows.Forms.Screen]::PrimaryScreen.Bounds; BackColor = 'Black'; TopMost = $true; ShowInTaskbar = $false }
        $fullScreen.Show(); [Windows.Forms.Application]::DoEvents()
        $active = [VtUi]::Activate($fullScreen.Handle)
        $state = 0
        $busy = Wait-Until { [Windows.Forms.Application]::DoEvents(); [void][VtUi]::SHQueryUserNotificationState([ref]$state); $state -in 2, 3, 4 } 5000
        if (-not $active -or -not $busy) { Write-Host "[salto] schermo intero: Windows non lo segnala ($state)" }
        else {
            Start-App
            $told = Wait-Log 'da proporre'
            Check 'programma a schermo intero: aspetta' ($told -and -not (Wait-Until { [Windows.Forms.Application]::DoEvents(); (Get-Dialog) -ne [IntPtr]::Zero } 5000))
            $fullScreen.Close(); [Windows.Forms.Application]::DoEvents()
            Check 'finito quello, compare' ((Wait-Dialog 10000) -ne [IntPtr]::Zero)
            [void](Stop-App)
        }
        $fullScreen.Dispose(); $fullScreen = $null
    }

    if (Test-Section 9) {
        "`n9. Installazione che non riesce"
        $installed = Get-Installed
        Start-App
        [void](Wait-Dialog)
        $locked = [IO.File]::Open($exe, 'Open', 'Read', 'Read') # occupato, come da un antivirus: si può avviare ma non sostituire
        try {
            $clock = [Diagnostics.Stopwatch]::StartNew()
            Push $now
            $back = Wait-Until { Test-Restarted '--update-failed' } 60000
        }
        finally { $locked.Dispose() }
        Check 'eseguibile occupato: riparte la versione di prima, e non è cambiato niente' ($back -and (Get-Installed) -eq $installed -and (Wait-Until { -not (Test-SetupRunning) } 20000)) ('{0:N0} s' -f $clock.Elapsed.TotalSeconds)
        $told = Wait-Log 'da proporre'
        Check 'non insiste: la finestra non torna, resta la voce nel menu' ($told -and -not (Wait-Until { (Get-Dialog) -ne [IntPtr]::Zero } 3000) -and (Get-Menu)[0] -eq $updateRow)
        Send-Command $idUpdate
        Check 'dal menu si può riprovare' ((Wait-Dialog) -ne [IntPtr]::Zero)

        # Come se la tray ci mettesse troppo a chiudersi: finita la sua, il mutex se lo prende la prova
        $mutex = New-Object Threading.Mutex $false, $trayMutex
        Push $now
        $held = $mutex.WaitOne(30000)
        $back = Wait-Until { Test-Restarted '--update-failed' } 60000
        [void](Wait-Until { -not (Test-SetupRunning) } 20000)
        Start-Sleep -Seconds 2
        $early = [VtUi]::Tray($trayClass) -ne [IntPtr]::Zero
        $mutex.ReleaseMutex(); $mutex.Dispose(); $mutex = $null
        $clock.Restart()
        $running = Wait-Until { [VtUi]::Tray($trayClass) -ne [IntPtr]::Zero } 10000
        Check 'tray lenta a chiudersi: riparte appena ha finito, e non è cambiato niente' ($held -and $back -and -not $early -and $running -and (Get-Installed) -eq $installed) ('{0:N1} s' -f $clock.Elapsed.TotalSeconds)
        [void](Stop-App)
    }

    if (Test-Section 8) {
        "`n8. Aggiorna ora"
        # Valori uguali per l'app ma scritti in un altro modo: se l'installer li riscrivesse si vedrebbe.
        if ($explorer -and $iniBefore) {
            [IO.File]::WriteAllText($ini, ([IO.File]::ReadAllText($ini, [Text.Encoding]::Default) -replace '(?m)^(Enabled|Suspended)=([01])(?=\r?$)', '$1=0$2'), [Text.Encoding]::Default)
        }
        Remove-ItemProperty $runKey -Name $app -ErrorAction SilentlyContinue # avvio con Windows spento dall'utente
        Set-ItemProperty $uninstallKey -Name 'Inno Setup: App Path' -Value "$root\altrove" # come se la cartella fosse stata spostata: si aggiorna quella in uso
        $stateOld = Get-DataState
        $processes = @(Get-Process $host_.Process -ErrorAction SilentlyContinue | ForEach-Object { $_.Id } | Sort-Object)
        Start-App
        $oldMod = Get-ModStamp $modFile
        if ($modBefore) { Check 'nelle finestre c''è la mod della versione in uso' (Wait-Until { Test-OnlyMod $oldMod } 30000) }
        [void](Wait-Dialog)
        $clock = [Diagnostics.Stopwatch]::StartNew()
        Push $now
        $updated = Wait-Until { Test-Restarted '--updated' } 60000
        Check 'si installa e riparte da sola' ($updated -and (Get-Apps).Count -eq 1 -and (Get-Apps)[0].Path -eq $exe -and -not (Test-Path "$root\altrove")) ('{0:N1} s' -f $clock.Elapsed.TotalSeconds)
        [void](Wait-Until { -not (Test-SetupRunning) } 20000)
        Check 'ora è la versione nuova' ((Get-ExeVersion $exe) -eq $version -and (Get-FileHash $exe).Hash -eq (Get-FileHash $buildExe).Hash) (Get-ExeVersion $exe)
        $different = @(Compare-Object $stateOld (Get-DataState) | ForEach-Object { ($_.InputObject -split ' ')[0] } | Sort-Object -Unique)
        Check 'impostazioni e dati identici' ($different.Count -eq 0) ($different -join ', ')
        Check 'avvio con Windows spento resta spento' ($null -eq (Get-Run))
        Check 'nel menu Start non è cambiato niente' (Test-Path (Join-Path ([Environment]::GetFolderPath('Programs')) "$testTitle.lnk"))
        Check 'stesse finestre aperte, stessi processi' ([VtUi]::CountWindows($host_.Window) -eq $windowsBefore -and -not (Compare-Object $processes @(Get-Process $host_.Process -ErrorAction SilentlyContinue | ForEach-Object { $_.Id } | Sort-Object))) "$windowsBefore finestre"
        $newMod = Get-ModStamp $modFile
        if ($modBefore) {
            $entered = $newMod -ne $oldMod -and (Wait-Until { Test-OnlyMod $newMod } 30000)
            Check 'nelle finestre entra la mod nuova, e solo quella' $entered ("dopo {0:N1} s" -f $clock.Elapsed.TotalSeconds)
        }
        Check 'il segnale che spegne la mod non resta' (Wait-Until { -not (Test-ModsOff) })
        $told = Wait-Log "^ultima versione $([regex]::Escape($version)), in uso $([regex]::Escape($version))\.$"
        Check 'la versione nuova non propone altro, e pulisce lo scaricamento' ($told -and (Get-Dialog) -eq [IntPtr]::Zero -and $null -eq (Get-Menu)[0] -and (Wait-Until { (Get-Downloads) -eq 0 }))
        [void](Stop-App)
    }

    if (Test-Section 10) {
        "`n10. Copia compilata dai sorgenti"
        Remove-Item -LiteralPath $devFile
        $asked = @($server.Requests).Count
        Start-App $buildExe
        Start-Sleep -Milliseconds 700
        $rows = Get-Menu
        Check 'nel suo menu l''opzione non c''è, e non controlla' ($null -eq $rows[0] -and $null -eq $rows[1] -and -not (Get-Log) -and @($server.Requests).Count -eq $asked)
        [void](Stop-App)
    }
}
finally {
    if ($mutex) { $mutex.Dispose() }
    if ($fullScreen) { $fullScreen.Dispose() }
    if ($server) { $server.Stop() }
    Remove-Item -LiteralPath $devFile -ErrorAction SilentlyContinue
    if (Get-Apps) { [void](Stop-App) }
    if (Test-Path (Join-Path $dir 'unins000.exe')) { Start-Process (Join-Path $dir 'unins000.exe') -ArgumentList '/VERYSILENT', '/SUPPRESSMSGBOXES', '/NORESTART' -Wait }
    Restore-Run
    if ($iniBefore) { [IO.File]::WriteAllBytes($ini, $iniBefore) }
    # Windows ricorda ogni icona della tray: si toglie quella della copia di prova
    Get-ChildItem 'HKCU:\Control Panel\NotifyIconSettings' -ErrorAction SilentlyContinue | Where-Object { $_.GetValue('ExecutablePath') -eq $exe } | Remove-Item -Recurse -ErrorAction SilentlyContinue
    if ($userTray) { Start-Process -FilePath $userTray -WorkingDirectory $env:USERPROFILE; [void](Wait-Until { Get-Apps }) }
    [void](Wait-Until { -not (Test-Path (Join-Path $dir 'unins000.exe')) })
    Remove-Item -LiteralPath $root -Recurse -Force -ErrorAction SilentlyContinue
}
"`nDopo la prova"
Check 'dati dell''utente identici' (-not (Compare-Object @($stateBefore) @(Get-DataState))) ((Compare-Object @($stateBefore) @(Get-DataState) | ForEach-Object { ($_.InputObject -split ' ')[0] } | Sort-Object -Unique) -join ', ')
Check 'avvio con Windows com''era' ((Get-Run) -eq $runBefore)
Check 'della copia di prova non resta niente' (-not (Test-Path $root) -and -not (Test-Path $uninstallKey) -and -not (Test-Path (Join-Path ([Environment]::GetFolderPath('Programs')) "$testTitle.lnk")))
Check 'la tray dell''utente è di nuovo quella di prima' ((Get-Apps | Select-Object -First 1).Path -eq $userTray)
if ($modBefore -and $userTray) {
    $userMod = Get-ModStamp (Join-Path (Split-Path $userTray) "${app}Mod.dll")
    Check 'e nelle finestre c''è di nuovo la sua mod' ((Wait-Until { Test-OnlyMod $userMod } 30000) -and -not (Test-ModsOff))
}
$failed = @($results | Where-Object { -not $_.Ok })
"`n$($results.Count - $failed.Count)/$($results.Count) riusciti"
$failed | ForEach-Object { "  non riuscito: $($_.Test)" }
exit $(if ($failed) { 1 } else { 0 })
