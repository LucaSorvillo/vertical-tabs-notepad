// VTabsNotepad.exe - launcher con icona nella tray.
//
// Resta in background, rileva ogni istanza del Blocco note (versione Store) e vi inietta
// VTabsNotepadMod.dll. Dal menu della tray si attivano/disattivano le feature: la mod osserva
// settings.ini e applica le modifiche al volo.
//
// Riga di comando:
//   VTabsNotepad.exe            avvia la tray (istanza singola)
//   VTabsNotepad.exe --inject   inietta la mod nei Notepad aperti ed esce
//   VTabsNotepad.exe --dump     chiede ai Notepad aperti di esportare l'albero XAML ed esce
//   VTabsNotepad.exe --reopen-tab  riapre la scheda chiusa nella finestra attiva (come Ctrl+Maiusc+T)
//   VTabsNotepad.exe --exit     chiude l'istanza della tray in esecuzione (come "Esci": la mod si spegne nei Notepad aperti)
//   VTabsNotepad.exe --exit --keep-mods  (compilazione, prove) chiude la tray lasciando la mod accesa
//   VTabsNotepad.exe --updated, --update-failed  (installer) avvia la tray e dice com'è andato l'aggiornamento

#include "Injector.h"
#include "Settings.h"
#include "Shared.h"
#include "TrayIcon.h"
#include "Updater.h"

#include <shellapi.h>
#include <shlobj.h>
#include <windowsx.h>

#include <cstdarg>
#include <cstdio>
#include <map>
#include <set>
#include <string>
#include <utility>

namespace
{
    constexpr wchar_t kWindowClass[] = L"VTabsNotepad.Launcher";
    constexpr wchar_t kMutexName[] = L"Local\\VTabsNotepad.Launcher";
    constexpr wchar_t kRunKey[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
    constexpr UINT WM_TRAY = WM_APP + 1;
    constexpr UINT_PTR kScanTimer = 1;
    constexpr UINT kScanIntervalMs = 2000;
    constexpr UINT_PTR kReplaceTimer = 2;
    // Quanto si aspetta che esca la mod di un'altra versione. Di solito meno di un secondo, ma con un suo menu aperto aspetta, e se
    // non trova come agganciarsi (Windows o Blocco note cambiati) fino alla 1.3.1 guarda una volta al minuto.
    constexpr ULONGLONG kReplaceMs = 75'000;
    // Letture di fila senza trovarla: una sola può sbagliare (mentre un processo carica moduli l'elenco a volte non si legge).
    constexpr int kReadingsWithout = 3;
    constexpr wchar_t kTrayGlyph = L'\xE90C'; // "DockLeft": solo se l'icona a contorno non si disegna

    enum MenuId : UINT
    {
        IdVerticalTabs = 100,
        IdBackToTop,
        IdReopenTab,
        IdNoSmoothScroll,
        IdAutostart,
        IdOpenData,
        IdDumpTree,
        IdDevMode,
        IdExit,
        IdExitKeepMods, // --exit --keep-mods (non nel menu)
        IdUpdateNow,    // in fondo: i numeri di quelle prima li usano i test
        IdCheckUpdates,
    };

    bool g_modsOffOnExit = false; // "Esci" (non --keep-mods)

    // dev-windows.txt limita la mod alle finestre di prova: se resta lì per sbaglio, la feature
    // sembra non funzionare. Il launcher lo segnala e permette di rimuoverlo.
    bool IsDevModeActive()
    {
        return GetFileAttributesW(npx::DevWindowsPath().c_str()) != INVALID_FILE_ATTRIBUTES;
    }

    UINT g_taskbarCreatedMsg = 0;
    UINT g_shellHookMsg = 0;
    HICON g_icon = nullptr;
    vtupdate::Updater g_updater;
    std::set<std::pair<DWORD, ULONGLONG>> g_handled; // (pid, ora di creazione) già gestiti
    std::map<std::pair<DWORD, ULONGLONG>, int> g_reinjected; // mod sparita e rimessa (al più 3 volte per processo)
    // All'avvio la tray guarda se nel Blocco note aperto c'è la mod di un'altra versione (app appena aggiornata), e la toglie. Finché
    // non ha finito non ne inietta nessuna: ogni tray si ritrova con la sua.
    bool g_replacing = false;
    ULONGLONG g_replaceStart = 0; // quando l'ha trovata (0 = non c'era)
    int g_readingsWithout = 0;

    void LauncherLog(const wchar_t* format, ...)
    {
        wchar_t message[1024];
        va_list args;
        va_start(args, format);
        _vsnwprintf_s(message, _TRUNCATE, format, args);
        va_end(args);

        SYSTEMTIME now;
        GetLocalTime(&now);
        wchar_t line[1200];
        _snwprintf_s(line, _TRUNCATE, L"%04u-%02u-%02u %02u:%02u:%02u %s\r\n", now.wYear, now.wMonth, now.wDay, now.wHour, now.wMinute,
                     now.wSecond, message);
        OutputDebugStringW(line);

        const std::wstring path = npx::LogDirectory() + L"\\launcher.log";
        const HANDLE file = CreateFileW(path.c_str(), FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_ALWAYS,
                                        FILE_ATTRIBUTE_NORMAL, nullptr);
        if (file != INVALID_HANDLE_VALUE)
        {
            char utf8[4096];
            const int bytes = WideCharToMultiByte(CP_UTF8, 0, line, -1, utf8, sizeof(utf8), nullptr, nullptr);
            DWORD written = 0;
            if (bytes > 1)
            {
                WriteFile(file, utf8, static_cast<DWORD>(bytes - 1), &written, nullptr);
            }
            CloseHandle(file);
        }
    }

    std::wstring ExeDirectory()
    {
        wchar_t path[MAX_PATH * 2]{};
        GetModuleFileNameW(nullptr, path, ARRAYSIZE(path));
        std::wstring dir = path;
        dir.resize(dir.find_last_of(L'\\'));
        return dir;
    }

    ULONGLONG ProcessCreationTime(DWORD pid)
    {
        ULONGLONG result = 0;
        if (HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid))
        {
            FILETIME creation{}, exit{}, kernel{}, user{};
            if (GetProcessTimes(process, &creation, &exit, &kernel, &user))
            {
                result = (static_cast<ULONGLONG>(creation.dwHighDateTime) << 32) | creation.dwLowDateTime;
            }
            CloseHandle(process);
        }
        return result;
    }

    // Mutex per processo attorno a "c'è già la mod? se no inietta": la tray e un'iniezione esplicita (--inject-pid) quasi
    // insieme caricherebbero la DLL due volte, con due riferimenti (con "Esci" la mod ne lascerebbe uno e la DLL
    // resterebbe nel Blocco note, spenta).
    struct InjectLock
    {
        HANDLE mutex = nullptr;
        explicit InjectLock(DWORD pid)
        {
            const std::wstring name = L"Local\\VTabsNotepad.Inject." + std::to_wstring(pid);
            mutex = CreateMutexW(nullptr, FALSE, name.c_str());
            if (mutex)
            {
                WaitForSingleObject(mutex, 15000);
            }
        }
        ~InjectLock()
        {
            if (mutex)
            {
                ReleaseMutex(mutex);
                CloseHandle(mutex);
            }
        }
        InjectLock(InjectLock const&) = delete;
        InjectLock& operator=(InjectLock const&) = delete;
    };

    // La mod si toglie da tutte le finestre del Blocco note aperte, come con "Esci" (vede comparire il file nella cartella dei
    // dati); le impostazioni restano quelle scelte. Rientra quando una tray riparte.
    bool SignalModsOff()
    {
        const HANDLE file = CreateFileW(npx::TrayExitedPath().c_str(), GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_DELETE, nullptr, CREATE_ALWAYS,
                                        FILE_ATTRIBUTE_NORMAL, nullptr);
        if (file == INVALID_HANDLE_VALUE)
        {
            return false;
        }
        static const char kText[] = "VTabsNotepad closed with Exit: the mod is off until the tray starts again.\r\n";
        DWORD written = 0;
        WriteFile(file, kText, sizeof(kText) - 1, &written, nullptr);
        CloseHandle(file);
        return true;
    }

    // Un Blocco note aperto ha la mod di un'altra versione?
    bool IsOtherModLoaded()
    {
        std::wstring dll;
        for (auto const& process : npx::FindNotepadProcesses())
        {
            std::wstring loaded;
            if (npx::GetModState(process.pid, &loaded) != npx::ModState::Loaded)
            {
                continue;
            }
            if (dll.empty())
            {
                dll = npx::PrepareModDll(ExeDirectory() + L"\\" + npx::kModDllName);
            }
            if (!dll.empty() && !npx::EqualsIgnoreCase(loaded, dll))
            {
                return true;
            }
        }
        return false;
    }

    // Inietta la mod in un processo Notepad, se non è già stato fatto.
    void HandleProcess(DWORD pid)
    {
        const std::pair key{ pid, ProcessCreationTime(pid) };
        if (g_replacing || g_handled.contains(key))
        {
            return;
        }

        const InjectLock lock(pid);
        const npx::ModState state = npx::GetModState(pid);
        if (state == npx::ModState::Unknown)
        {
            return; // elenco dei moduli non leggibile adesso: si riprova al prossimo controllo
        }
        g_handled.insert(key);
        if (state == npx::ModState::Loaded)
        {
            LauncherLog(L"PID %lu: mod già presente.", pid);
            return;
        }

        const std::wstring dll = npx::PrepareModDll(ExeDirectory() + L"\\" + npx::kModDllName);
        if (dll.empty())
        {
            LauncherLog(L"PID %lu: %s non trovata accanto a VTabsNotepad.exe.", pid, npx::kModDllName);
            return;
        }

        std::wstring error;
        if (npx::InjectDll(pid, dll, error))
        {
            LauncherLog(L"PID %lu: mod iniettata (%s).", pid, dll.c_str());
        }
        else
        {
            LauncherLog(L"PID %lu: iniezione fallita - %s", pid, error.c_str());
        }
    }

    void ScanProcesses()
    {
        if (g_replacing)
        {
            return;
        }
        const auto processes = npx::FindNotepadProcesses();

        // Dimentica i processi terminati. In quelli gestiti la mod deve esserci ancora: se non c'è (si è tolta per un
        // "Esci" di una tray precedente, finito dopo il nostro controllo), la si rimette.
        std::set<std::pair<DWORD, ULONGLONG>> alive;
        std::set<std::pair<DWORD, ULONGLONG>> running;
        for (auto const& process : processes)
        {
            const std::pair key{ process.pid, ProcessCreationTime(process.pid) };
            running.insert(key);
            if (!g_handled.contains(key))
            {
                continue;
            }
            if (npx::GetModState(process.pid) == npx::ModState::NotLoaded)
            {
                int& count = g_reinjected[key];
                if (count < 3)
                {
                    ++count;
                    LauncherLog(L"PID %lu: la mod non c'è più, si rimette.", process.pid);
                    continue; // non più gestito: HandleProcess la inietta di nuovo
                }
            }
            alive.insert(key);
        }
        g_handled = std::move(alive);
        std::erase_if(g_reinjected, [&running](auto const& entry) { return !running.contains(entry.first); });

        for (auto const& process : processes)
        {
            HandleProcess(process.pid);
        }
    }

    void RequestReopenTab()
    {
        for (auto const& process : npx::FindNotepadProcesses())
        {
            if (HANDLE event = OpenEventW(EVENT_MODIFY_STATE, FALSE, npx::ReopenTabEventName(process.pid).c_str()))
            {
                SetEvent(event);
                CloseHandle(event);
            }
        }
    }

    void RequestDump()
    {
        for (auto const& process : npx::FindNotepadProcesses())
        {
            if (HANDLE event = OpenEventW(EVENT_MODIFY_STATE, FALSE, npx::DumpTreeEventName(process.pid).c_str()))
            {
                SetEvent(event);
                CloseHandle(event);
                LauncherLog(L"PID %lu: richiesto dump dell'albero XAML.", process.pid);
            }
        }
    }

    bool IsAutostartEnabled()
    {
        wchar_t value[MAX_PATH * 2]{};
        DWORD size = sizeof(value);
        return RegGetValueW(HKEY_CURRENT_USER, kRunKey, npx::kAppName, RRF_RT_REG_SZ, nullptr, value, &size) == ERROR_SUCCESS;
    }

    void SetAutostart(bool enable)
    {
        HKEY key = nullptr;
        if (RegOpenKeyExW(HKEY_CURRENT_USER, kRunKey, 0, KEY_SET_VALUE, &key) != ERROR_SUCCESS)
        {
            return;
        }
        if (enable)
        {
            wchar_t exe[MAX_PATH * 2]{};
            GetModuleFileNameW(nullptr, exe, ARRAYSIZE(exe));
            const std::wstring command = L"\"" + std::wstring{ exe } + L"\"";
            RegSetValueExW(key, npx::kAppName, 0, REG_SZ, reinterpret_cast<const BYTE*>(command.c_str()),
                           static_cast<DWORD>((command.size() + 1) * sizeof(wchar_t)));
        }
        else
        {
            RegDeleteValueW(key, npx::kAppName);
        }
        RegCloseKey(key);
    }

    void UpdateTrayIcon(HWND hwnd, DWORD message)
    {
        const UINT dpi = GetDpiForWindow(hwnd);
        const int size = GetSystemMetricsForDpi(SM_CXSMICON, dpi ? dpi : USER_DEFAULT_SCREEN_DPI);
        // Blocco note a contorno che richiama il Blocco note (scelta dell'utente: monocromo, non l'icona di
        // Windows); il glifo solo se GDI+ non parte.
        HICON icon = npx::CreateNotepadOutlineIcon(size, npx::IsTaskbarLight());
        if (!icon)
        {
            icon = npx::CreateGlyphIcon(kTrayGlyph, size, npx::IsTaskbarLight());
        }

        NOTIFYICONDATAW data{ sizeof(data) };
        data.hWnd = hwnd;
        data.uID = 1;
        data.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP | NIF_SHOWTIP;
        data.uCallbackMessage = WM_TRAY;
        data.hIcon = icon;
        wcscpy_s(data.szTip, npx::kAppName); // solo il nome dell'app
        Shell_NotifyIconW(message, &data);
        if (message == NIM_ADD)
        {
            data.uVersion = NOTIFYICON_VERSION_4;
            Shell_NotifyIconW(NIM_SETVERSION, &data);
        }

        if (g_icon)
        {
            DestroyIcon(g_icon);
        }
        g_icon = icon;
    }

    // Fumetto della tray, per gli aggiornamenti: com'è andata, o cosa manca.
    void ShowNotice(HWND hwnd, std::wstring const& text, DWORD icon)
    {
        NOTIFYICONDATAW data{ sizeof(data) };
        data.hWnd = hwnd;
        data.uID = 1;
        data.uFlags = NIF_INFO;
        data.dwInfoFlags = icon;
        wcscpy_s(data.szInfoTitle, npx::kAppName);
        wcsncpy_s(data.szInfo, text.c_str(), _TRUNCATE);
        Shell_NotifyIconW(NIM_MODIFY, &data);
    }

    void RemoveTrayIcon(HWND hwnd)
    {
        NOTIFYICONDATAW data{ sizeof(data) };
        data.hWnd = hwnd;
        data.uID = 1;
        Shell_NotifyIconW(NIM_DELETE, &data);
    }

    void ShowTrayMenu(HWND hwnd, POINT anchor)
    {
        const npx::Settings settings = npx::Settings::Load();

        HMENU menu = CreatePopupMenu();
        if (const std::wstring version = g_updater.Available(); !version.empty())
        {
            AppendMenuW(menu, MF_STRING, IdUpdateNow, (npx::Tr(L"Update to version ", L"Aggiorna alla versione ") + version + L"\x2026").c_str());
            AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
        }
        AppendMenuW(menu, MF_STRING | (settings.verticalTabs ? MF_CHECKED : 0), IdVerticalTabs, npx::Tr(L"Vertical tabs", L"Schede verticali"));
        AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(menu, MF_STRING | (settings.backToTop ? MF_CHECKED : 0), IdBackToTop, npx::Tr(L"Back-to-top button", L"Pulsante «Torna su»"));
        AppendMenuW(menu, MF_STRING | (settings.reopenTab ? MF_CHECKED : 0), IdReopenTab, npx::Tr(L"Reopen closed tabs with Ctrl+Shift+T", L"Riapri la scheda chiusa con Ctrl+Maiusc+T"));
        AppendMenuW(menu, MF_STRING | (settings.noSmoothScroll ? MF_CHECKED : 0), IdNoSmoothScroll, npx::Tr(L"Turn off smooth scrolling", L"Disattiva lo scorrimento fluido"));
        AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(menu, MF_STRING | (IsAutostartEnabled() ? MF_CHECKED : 0), IdAutostart, npx::Tr(L"Start with Windows", L"Avvia con Windows"));
        if (g_updater.Active())
        {
            AppendMenuW(menu, MF_STRING | (settings.checkUpdates ? MF_CHECKED : 0), IdCheckUpdates,
                        npx::Tr(L"Check for updates at startup", L"Controlla gli aggiornamenti all'avvio"));
        }
        AppendMenuW(menu, MF_STRING, IdOpenData, npx::Tr(L"Open settings and log folder", L"Apri cartella impostazioni e log"));
        AppendMenuW(menu, MF_STRING, IdDumpTree, npx::Tr(L"Export XAML tree (diagnostics)", L"Esporta albero XAML (diagnostica)"));
        if (IsDevModeActive())
        {
            AppendMenuW(menu, MF_STRING, IdDevMode, npx::Tr(L"Turn off dev mode (test windows only)", L"Disattiva modalità sviluppo (solo finestre di prova)"));
        }
        AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(menu, MF_STRING, IdExit, npx::Tr(L"Exit", L"Esci"));

        // Necessario perché il menu si chiuda cliccando altrove.
        SetForegroundWindow(hwnd);
        const UINT align = GetSystemMetrics(SM_MENUDROPALIGNMENT) ? TPM_RIGHTALIGN : TPM_LEFTALIGN;
        TrackPopupMenuEx(menu, TPM_RIGHTBUTTON | TPM_BOTTOMALIGN | align, anchor.x, anchor.y, hwnd, nullptr);
        PostMessageW(hwnd, WM_NULL, 0, 0);
        DestroyMenu(menu);
    }

    void OnMenuCommand(HWND hwnd, UINT id)
    {
        npx::Settings settings = npx::Settings::Load();
        switch (id)
        {
        case IdVerticalTabs:
            settings.verticalTabs = !settings.verticalTabs;
            settings.Save();
            break;
        case IdBackToTop:
            settings.backToTop = !settings.backToTop;
            settings.Save();
            break;
        case IdReopenTab:
            settings.reopenTab = !settings.reopenTab;
            settings.Save();
            break;
        case IdNoSmoothScroll:
            settings.noSmoothScroll = !settings.noSmoothScroll;
            settings.Save();
            break;
        case IdAutostart:
            SetAutostart(!IsAutostartEnabled());
            break;
        case IdUpdateNow:
            g_updater.ShowPrompt();
            break;
        case IdCheckUpdates:
            settings.checkUpdates = !settings.checkUpdates;
            settings.Save();
            LauncherLog(L"Controllo degli aggiornamenti all'avvio: %s.", settings.checkUpdates ? L"sì" : L"no");
            g_updater.SetEnabled(settings.checkUpdates);
            break;
        case IdOpenData:
            ShellExecuteW(hwnd, L"open", npx::DataDirectory().c_str(), nullptr, nullptr, SW_SHOWNORMAL);
            break;
        case IdDumpTree:
            RequestDump();
            ShellExecuteW(hwnd, L"open", npx::LogDirectory().c_str(), nullptr, nullptr, SW_SHOWNORMAL);
            break;
        case IdDevMode:
            DeleteFileW(npx::DevWindowsPath().c_str());
            UpdateTrayIcon(hwnd, NIM_MODIFY);
            LauncherLog(L"Modalità sviluppo disattivata (dev-windows.txt rimosso).");
            break;
        case IdExit:
            g_modsOffOnExit = true; // alla fine di wWinMain
            DestroyWindow(hwnd);
            break;
        case IdExitKeepMods:
            LauncherLog(L"Uscita con --keep-mods: la mod resta accesa.");
            DestroyWindow(hwnd);
            break;
        default:
            break;
        }
    }

    // All'avvio della tray. Dopo "Esci" la mod che è ancora nel Blocco note si riaccende (vede sparire il file); quella di
    // un'altra versione invece deve finire di uscire: se si riaccendesse, resterebbe lei fino alla chiusura del Blocco note.
    void TurnModsOn(HWND hwnd)
    {
        const bool other = IsOtherModLoaded();
        if (other)
        {
            g_readingsWithout = 0;
            if (!g_replaceStart)
            {
                LauncherLog(L"Nel Blocco note aperto c'è la mod di un'altra versione: la si toglie, poi entra questa.");
                SignalModsOff();
                g_replaceStart = GetTickCount64();
            }
            if (GetTickCount64() - g_replaceStart < kReplaceMs)
            {
                return; // si riguarda al prossimo scatto del timer
            }
        }
        else if (++g_readingsWithout < kReadingsWithout)
        {
            return;
        }
        const std::wstring exited = npx::TrayExitedPath();
        const bool off = GetFileAttributesW(exited.c_str()) != INVALID_FILE_ATTRIBUTES;
        if (off && !DeleteFileW(exited.c_str()))
        {
            return; // lo tiene aperto un altro programma, e finché c'è la mod che entra si toglie da sé: si riprova
        }
        KillTimer(hwnd, kReplaceTimer);
        g_replacing = false;
        if (other)
        {
            LauncherLog(L"La mod dell'altra versione non è uscita: resta fino alla chiusura del Blocco note.");
            if (npx::Settings::Load().verticalTabs)
            {
                ShowNotice(hwnd,
                           npx::Tr(L"The open Notepad windows still have the vertical tabs of the previous version. To get the new ones, close "
                                   L"Notepad and open it again.",
                                   L"Nelle finestre aperte del Blocco note ci sono ancora le schede verticali della versione precedente. Per "
                                   L"avere quelle nuove chiudi il Blocco note e riaprilo."),
                           NIIF_WARNING);
            }
        }
        else if (off)
        {
            LauncherLog(L"La mod si riaccende nelle finestre del Blocco note aperte.");
        }
        ScanProcesses();
    }

    LRESULT CALLBACK WindowProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam)
    {
        switch (message)
        {
        case WM_CREATE:
            g_shellHookMsg = RegisterWindowMessageW(L"SHELLHOOK");
            RegisterShellHookWindow(hwnd);
            UpdateTrayIcon(hwnd, NIM_ADD);
            g_replacing = true;
            SetTimer(hwnd, kReplaceTimer, 150, nullptr);
            TurnModsOn(hwnd);
            SetTimer(hwnd, kScanTimer, kScanIntervalMs, nullptr);
            return 0;

        case WM_TIMER:
            if (wParam == kScanTimer)
            {
                ScanProcesses();
            }
            else if (wParam == kReplaceTimer)
            {
                TurnModsOn(hwnd);
            }
            return 0;

        case WM_TRAY:
            switch (LOWORD(lParam))
            {
            case WM_CONTEXTMENU:
            case NIN_SELECT:
            case NIN_KEYSELECT:
                // Con NOTIFYICON_VERSION_4 le coordinate del punto di ancoraggio arrivano in wParam.
                ShowTrayMenu(hwnd, POINT{ GET_X_LPARAM(wParam), GET_Y_LPARAM(wParam) });
                break;
            default:
                break;
            }
            return 0;

        case WM_COMMAND:
            OnMenuCommand(hwnd, LOWORD(wParam));
            return 0;

        case WM_SETTINGCHANGE:
            if (lParam && wcscmp(reinterpret_cast<const wchar_t*>(lParam), L"ImmersiveColorSet") == 0)
            {
                UpdateTrayIcon(hwnd, NIM_MODIFY);
            }
            return 0;

        case WM_DPICHANGED:
            UpdateTrayIcon(hwnd, NIM_MODIFY);
            return 0;

        case WM_DESTROY:
            KillTimer(hwnd, kScanTimer);
            KillTimer(hwnd, kReplaceTimer);
            DeregisterShellHookWindow(hwnd);
            RemoveTrayIcon(hwnd);
            PostQuitMessage(0);
            return 0;

        default:
            break;
        }

        if (message == g_taskbarCreatedMsg && g_taskbarCreatedMsg != 0)
        {
            UpdateTrayIcon(hwnd, NIM_ADD); // explorer riavviato
            return 0;
        }
        if (message == g_shellHookMsg && g_shellHookMsg != 0)
        {
            if (wParam == HSHELL_WINDOWCREATED)
            {
                DWORD pid = 0;
                GetWindowThreadProcessId(reinterpret_cast<HWND>(lParam), &pid);
                if (pid && npx::IsStoreNotepadPath(npx::ProcessImagePath(pid)))
                {
                    HandleProcess(pid);
                }
            }
            return 0;
        }
        return DefWindowProcW(hwnd, message, wParam, lParam);
    }

    bool HasArgument(const wchar_t* argument)
    {
        int count = 0;
        LPWSTR* args = CommandLineToArgvW(GetCommandLineW(), &count);
        bool found = false;
        for (int i = 1; i < count && !found; ++i)
        {
            found = npx::EqualsIgnoreCase(args[i], argument);
        }
        LocalFree(args);
        return found;
    }

    // Valore che segue un'opzione, es. "--inject-pid 1234" -> 1234. 0 se assente.
    DWORD ArgumentValue(const wchar_t* name)
    {
        int count = 0;
        LPWSTR* args = CommandLineToArgvW(GetCommandLineW(), &count);
        DWORD value = 0;
        for (int i = 1; i < count - 1; ++i)
        {
            if (npx::EqualsIgnoreCase(args[i], name))
            {
                value = static_cast<DWORD>(_wtoi(args[i + 1]));
                break;
            }
        }
        LocalFree(args);
        return value;
    }

    // Avviata dall'installer (--updated, --update-failed) mentre la tray di prima si sta ancora chiudendo, per esempio perché il
    // Blocco note non risponde: la si aspetta, altrimenti non ne resterebbe nessuna. Torna false se ce n'è una in funzione.
    bool WaitForPreviousTray(HANDLE mutex)
    {
        for (const ULONGLONG start = GetTickCount64();;)
        {
            const DWORD result = WaitForSingleObject(mutex, 500);
            if (result != WAIT_TIMEOUT)
            {
                return result == WAIT_OBJECT_0 || result == WAIT_ABANDONED; // ora il mutex è di questa
            }
            // Chi si sta chiudendo non ha più la finestra, o sta per toglierla.
            if (FindWindowW(kWindowClass, nullptr) && GetTickCount64() - start > 60'000)
            {
                return false;
            }
        }
    }
}

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR, int)
{
    if (const DWORD targetPid = ArgumentValue(L"--inject-pid"))
    {
        // Inietta solo nel processo indicato (utile in sviluppo per non toccare le altre finestre).
        if (npx::IsStoreNotepadPath(npx::ProcessImagePath(targetPid)))
        {
            HandleProcess(targetPid);
        }
        else
        {
            LauncherLog(L"--inject-pid %lu: non è un Blocco note (Store) valido.", targetPid);
        }
        return 0;
    }
    if (HasArgument(L"--inject"))
    {
        ScanProcesses();
        return 0;
    }
    if (HasArgument(L"--dump"))
    {
        RequestDump();
        return 0;
    }
    if (HasArgument(L"--reopen-tab"))
    {
        RequestReopenTab();
        return 0;
    }
    if (HasArgument(L"--exit"))
    {
        if (HWND existing = FindWindowW(kWindowClass, nullptr))
        {
            PostMessageW(existing, WM_COMMAND, HasArgument(L"--keep-mods") ? IdExitKeepMods : IdExit, 0);
        }
        return 0;
    }

    const bool updateFailed = HasArgument(L"--update-failed");
    const bool updated = HasArgument(L"--updated");
    HANDLE mutex = CreateMutexW(nullptr, TRUE, kMutexName);
    if (GetLastError() == ERROR_ALREADY_EXISTS && !((updated || updateFailed) && WaitForPreviousTray(mutex)))
    {
        return 0; // già in esecuzione: i Blocco note nuovi li vede quella
    }

    // Crea settings.ini con i valori predefiniti, così è facile modificarlo a mano.
    if (GetFileAttributesW(npx::SettingsPath().c_str()) == INVALID_FILE_ATTRIBUTES)
    {
        npx::Settings{}.Save();
    }
    g_taskbarCreatedMsg = RegisterWindowMessageW(L"TaskbarCreated");

    WNDCLASSEXW windowClass{ sizeof(windowClass) };
    windowClass.lpfnWndProc = WindowProc;
    windowClass.hInstance = instance;
    windowClass.lpszClassName = kWindowClass;
    RegisterClassExW(&windowClass);

    // Finestra top-level mai mostrata: serve per tray, shell hook e timer.
    HWND hwnd = CreateWindowExW(WS_EX_TOOLWINDOW, kWindowClass, npx::kAppName, WS_OVERLAPPED, 0, 0, 0, 0, nullptr, nullptr, instance, nullptr);
    if (!hwnd)
    {
        return 1;
    }
    LauncherLog(L"VTabsNotepad avviato (%s).", ExeDirectory().c_str());
    if (IsDevModeActive())
    {
        LauncherLog(L"Attenzione: modalità sviluppo attiva (%s): la mod agisce solo sulle finestre elencate.",
                    npx::DevWindowsPath().c_str());
    }

    const bool checkUpdates = npx::Settings::Load().checkUpdates;
    vtupdate::App app;
    app.name = npx::kAppName;
    app.title = L"Vertical Tabs for Notepad";
    app.repository = L"LucaSorvillo/vertical-tabs-notepad";
    app.dataFolder = npx::DataDirectory();
    app.italian = npx::UiItalian();
    app.log = [](std::wstring const& text) { LauncherLog(L"%s", text.c_str()); };
    g_updater.Start(std::move(app), checkUpdates, updateFailed);
    if (updateFailed)
    {
        // (con il controllo spento nel menu la voce non c'è)
        ShowNotice(hwnd,
                   npx::Tr(L"The update didn't work: you still have version ", L"Aggiornamento non riuscito: resta la versione ") + vtupdate::OwnVersion() +
                       (checkUpdates ? npx::Tr(L". You can try again from this icon's menu.", L". Puoi riprovare dal menu di questa icona.") : L"."),
                   NIIF_WARNING);
    }
    else if (updated)
    {
        ShowNotice(hwnd, npx::Tr(L"Updated to version ", L"Aggiornato alla versione ") + vtupdate::OwnVersion() + L".", NIIF_INFO);
    }

    MSG message;
    while (GetMessageW(&message, nullptr, 0, 0) > 0)
    {
        TranslateMessage(&message);
        DispatchMessageW(&message);
    }

    g_updater.Stop();
    if (g_modsOffOnExit)
    {
        if (SignalModsOff())
        {
            LauncherLog(L"Esci: la mod si spegne nelle finestre del Blocco note aperte.");
        }
        else
        {
            LauncherLog(L"Esci: segnale per la mod non scritto (%lu): la mod resta accesa fino alla chiusura del Blocco note.", GetLastError());
        }
    }
    LauncherLog(L"VTabsNotepad chiuso.");
    if (g_icon)
    {
        DestroyIcon(g_icon);
    }
    ReleaseMutex(mutex);
    CloseHandle(mutex);
    return 0;
}
