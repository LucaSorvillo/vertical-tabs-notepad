# Architecture

A technical overview of VTabsNotepad. The complete development notes, with the reasons behind each choice, are
in [DESIGN-NOTES.it.md](DESIGN-NOTES.it.md) (Italian). Code comments are in Italian too.

## Overview

```
VTabsNotepad.exe (tray launcher)                    Notepad.exe (one process, all windows)
├─ settings.ini, tray menu, autostart               ├─ Win32 frame + XAML islands (tabs, menu bar,
├─ finds Notepad processes (Toolhelp)               │  status bar, scrollbars) + RichEdit editor
└─ injects ──────── CreateRemoteThread ──────────►  └─ VTabsNotepadMod.dll
                    LoadLibraryW                       ├─ Discovery: vtable hooks + UI Automation search
                                                       ├─ per window: WindowLayout + features
                                                       └─ own XAML islands (column, back-to-top)
```

The modern Notepad is a Win32 window hosting several WinUI 3 XAML islands (tab bar, menu bar, status bar,
scrollbars) and a `RichEdit` editor, which runs on its own thread for each tab. A single process serves all
windows.

## Launcher (`src/launcher`)

- `main.cpp`: tray icon and menu, settings, "start with Windows" (`HKCU\...\Run`), command line
  (`--exit`, `--exit --keep-mods`, `--inject`, `--inject-pid <pid>`, `--reopen-tab`, `--dump`; the setup adds
  `--updated` or `--update-failed` after an update).
- `Injector.cpp`: finds Notepad processes (Toolhelp snapshots, checked again when the shell hook reports a new
  window) and skips those that already have the module. The DLL is copied to
  `%LOCALAPPDATA%\VTabsNotepad\runtime\<stamp>\` (stamp = time and size of the file) and that copy is loaded
  with `CreateRemoteThread` + `LoadLibraryW`. The installed DLL is therefore never locked, and a new build can
  be installed while Notepad runs. Old copies are deleted when no longer in use. A per-process mutex
  (`Local\VTabsNotepad.Inject.<pid>`) guards "already loaded? then inject" (two injections at once would leave two
  references to the DLL), and every 2 s the tray checks that the processes it handled still have the module (it
  injects it again, at most 3 times per process).
- `Updater.cpp`, `UpdateDialog.cpp`: the check for a new version when the app starts, the window that offers it, download
  and installation (see [Updates](#updates-updatercpp-updatedialogcpp)).
- `TrayIcon.cpp`: the monochrome icon, drawn with GDI+ at the exact size for the current DPI and theme.

## Shared code (`src/common`)

`Settings` reads and writes `settings.ini`. The module reads it too: it watches the data folder
(`FindFirstChangeNotificationW`) and applies the new settings as soon as the tray menu changes them. `Shared`
holds paths and names shared by launcher and module.

## Updates (`Updater.cpp`, `UpdateDialog.cpp`)

These files are identical in VTabsExplorer and VTabsNotepad. What differs (name, repository, data folder, language)
comes from `main.cpp` in `vtupdate::App`.

- **Check.** 15 s after the tray app starts, a thread asks for
  `https://github.com/<repository>/releases/latest/download/update.txt`. It uses WinHTTP asynchronously, so closing the app
  or cancelling a download never waits for the network. The `User-Agent` is `VTabsNotepad/<version>`; nothing else is sent.
  With no network, or with an answer that isn't valid, it tries again after 1, 3, 10, 30 and 60 minutes, then at the
  next start. Only an installed copy checks (`unins000.exe` next to the executable). The running version is the one in the
  executable's own resources.
- **`update.txt`** is attached to every release: app, version, name, size and SHA-256 of the setup, one line of news in
  English and in Italian, and as its last line an ECDSA P-256 signature of everything above. The public key is in
  `Updater.cpp`. The private key is in the Windows key store of the PC that publishes, never in the repository or on
  GitHub, so somebody who got into the GitHub account couldn't make the app install anything. A file with a wrong
  signature, of the other app, or with something after the signature is discarded.
- **Window.** A dialog with standard Windows controls, so the keyboard, screen readers and scaling work, painted in light
  or dark. It comes to the front without being activated. It waits while a program is full screen
  (`SHQueryUserNotificationState`), and a mutex shared by the two apps (`Local\VTabs.UpdatePrompt`) shows one window at
  a time. It runs on its own thread.
- **Installation.** The setup is saved in `update\` in the data folder. Its hash is computed through a handle that stays
  open, without write sharing, until the setup has started: the file that runs is the file that was checked. The setup runs
  with `/VERYSILENT /UPDATE=1 /DIR=<the app's folder>`. With `/UPDATE=1` it leaves the options, the Start menu and "start with
  Windows" alone. It sends `--exit` to the app, then waits, for 2 minutes at most, for its mutex and until the executable
  and the module can both be replaced. Only then does it copy the files and start the new version with `--updated`, which
  shows a notification. If it can't, it changes nothing and starts the previous version again with `--update-failed`. With either
  option the app waits for a previous tray app that is still closing.
- **Module.** Every tray app ends up with its own module in the open windows. When it starts, it compares the paths of the
  modules already loaded with its own copy in `runtime\`. If one belongs to another version, it leaves (or creates)
  `tray-exited.txt` until that module has gone (three readings in a row, because a module list can be unreadable for a
  moment). Then it deletes the file and injects its own (`TurnModsOn` in `main.cpp`). It usually takes less than a second. If
  the old module is still there after 75 s, it goes back to work, and a notification asks to close Notepad and open it again.
- **Hardening.** The tray app reads data from the network, so its executable is built with Control Flow Guard and marked as
  compatible with the processor's shadow stack (CET). The module isn't: it runs inside Notepad, under its rules.
- **Publishing.** The files of a release are the ones that GitHub Actions builds from the commit on `main`, tested and
  published as they are. `tools\New-UpdateFile.ps1 -NotesEn … -NotesIt …` writes `dist\update.txt` for that setup and signs
  it, on the PC that has the key. With the setup installed and running, `tools\Watch-Defender.ps1` then watches Microsoft
  Defender for 40 minutes: the verdict of its online service comes minutes after a new file is first seen, and a scan on the
  PC doesn't predict it. The release is prepared as a draft with both files attached, then published, so nobody finds it
  half ready.
- **Tests.** `tools\test\Test-Update.ps1` installs a test copy with another name and `AppId`, lowers its version number and
  serves `update.txt` and the setup from a local server. `dev-update.txt` in the data folder gives the app its port: the
  address is always `127.0.0.1`. The signature is still checked, and test files have a different first line, which the app
  refuses from GitHub.

## Module (`src/mod`)

### Finding the windows (`Discovery.cpp`)

`dllmain.cpp` starts a bootstrap thread. It waits for the WinUI runtime; then `Discovery` replaces a few entries in
the method tables (vtables) of public WinUI interfaces, once per process, on a window's UI thread:

- `IFrameworkElementOverrides::OnApplyTemplate` of `TabView` and `MenuBar` (WinUI controls built by composition, so
  XAML calls them through the vtable): every new tab bar and menu bar presents itself.
- `IFrameworkElementOverrides::MeasureOverride` of `NotepadXamlUI.ScrollBar` (a Notepad `UserControl`; XAML calls
  the layout of custom types through the vtable): the editor's scrollbars.
- For the windows already open, a UI Automation search of each XAML island of the window makes XAML call
  `GetAutomationControlTypeCore` of the `TabViewItem` and `MenuBarItem` peers and `OnCreateAutomationPeer` of
  `NotepadXamlUI.ScrollBar` (it has no peer of its own, so XAML asks again at every visit). Outside our searches
  these hooks do nothing.
- `IFrameworkElementOverrides::MeasureOverride` of `TabView`, only if that search finds nothing. Because of a bug in
  Windows' `UIAutomationCore.dll`, a window can stop answering UI Automation for good. `ProbeLayout` then makes the island
  2 DIP narrower for a moment: XAML measures its content again, and the tab bar presents itself. The module starts working
  on it when the island has its own width back. The scrollbars present themselves as soon as the module moves them. The menu
  bar doesn't (XAML measures it without going through the vtable): it still moves to the title row, but it keeps Notepad's
  color and its empty parts don't drag the window.

Every hook calls the original first and keeps only a weak reference; the rest happens on the window's thread. An
island that appears or becomes visible later (the vertical scrollbar, the find bar) is searched once. Until 1.2.3
the module used XAML diagnostics (`InitializeXamlDiagnosticsEx` with its own DLL as the "TAP"): the XAML runtime
loaded the DLL again and kept its object for good, so the module could never leave Notepad.

The C++/WinRT projections of `NotepadXamlUI.idl` (see [Build and tests](#build-and-tests)) give typed access to
`TabsBar`, `TabItemViewModel` and their commands (`ReorderTab`, `SelectTabByTabId`, ...).

### Per-window layout (`WindowLayout.cpp`)

- Keeps the rectangle Notepad gives to each child window and translates it out of the column. It
  re-aligns on `WM_SIZE`, right after the activation messages, on WinEvents and with a periodic check.
- **Activation.** Notepad re-applies its own rectangles every time the window is activated, without a size
  change. `PositionPin.cpp` keeps the windows the layout moves (editor, text surface, scrollbar islands, menu
  bar) where they are: a subclass on each window's own thread turns a `WM_WINDOWPOSCHANGING` that asks again for
  the same natural rectangle into "no move". Otherwise the editor was resized in the middle of the click that
  activated the window: the click landed on another line and `RichEdit` scrolled the caret into view.
- In the hidden title row a plain click activates the window without entering the move loop (`DragDetect`).
  Leaving that loop makes the input stack ask the editor for the caret position (`IMR_QUERYCHARPOSITION`) and
  `RichEdit` scrolls it into view, as Notepad itself does on its own title bar. Dragging, double-click and
  right-click are unchanged.
- Hides the title row: the menu bar moves up next to the window buttons, and the editor and its scrollbars
  grow upwards.
- **Floating islands** (the <kbd>Ctrl</kbd>+<kbd>F</kbd> find bar) are moved with the editor at their natural size,
  never resized, because their content is laid out for that size. They are never raised in Z-order either:
  the editor clips its siblings, and raising them would leave a black band.
- Window **regions** with holes make the empty parts of the column and of the menu bar behave as the title bar
  (drag, double-click, system menu). XAML islands don't use `WM_NCHITTEST`, so `HTTRANSPARENT` isn't enough.
- Notepad's main window has no `WS_CLIPCHILDREN`. After its own `WM_PAINT`, the part of the editor it painted
  over is invalidated.

### Window chrome

- `Glass.cpp`: Notepad extends the frame into the client area (`DwmExtendFrameIntoClientArea`) down to the
  menu bar. With the title row hidden, that would turn the top of the editor lighter: an import-table hook
  caps the top margin at the editor.
- `CaptionButtons.cpp`: the DWM caption buttons are hidden with the undocumented `0x10000` flag of
  `SetWindowThemeAttribute(WTA_NONCLIENT)`, the one the Windows App SDK uses. They are replaced by a layered
  child window drawn with Direct2D: same glyphs and colors as Windows 11, `HTMINBUTTON`/`HTMAXBUTTON`/`HTCLOSE`
  hit-testing, system menu and tooltips. Its alpha is 1/255 where it looks transparent, otherwise clicks would
  pass through.

### Features (`src/mod/features`)

| File | Feature |
| --- | --- |
| `VerticalTabs.cpp` | The column: a `ListView` of rows bound to Notepad's tab view models, in its own `DesktopWindowXamlSource` with a `MicaBackdrop`. Switch, close, new tab, drag reordering (`TabsBar.ReorderTab`), Notepad's context menu shown on the real tab plus the "Tab color" submenu, collapse, width. |
| `BackToTop.cpp` | Listens to the `ViewChanged` event of Notepad's vertical `ScrollViewer`. The button lives in its own layered island; it is hidden with opacity and `WS_EX_TRANSPARENT` instead of `ShowWindow`, because showing or hiding a window makes Windows synthesize a `WM_MOUSEMOVE` that changes Notepad's scrollbar. |
| `ReopenTab.cpp` | Detects closed tabs from `TabItems` changes, with a 0.5 s grace period because a reorder also removes and re-adds a tab. Stores path, position and color in `closed-tabs.txt`, behind a named mutex. Reopens a file by launching Notepad with it, then moves the new tab to its old place, gives it back its color (through the column, so the row updates at once) and selects it after Notepad's own selection change. <kbd>Ctrl</kbd>+<kbd>Shift</kbd>+<kbd>T</kbd> is registered with `RegisterHotKey` only while the window is active. |
| `WheelScroll.cpp` | A per-thread `WH_GETMESSAGE` hook on each editor thread turns `WM_MOUSEWHEEL` into `EM_LINESCROLL`, with a pixel fallback clamped to the end of the document. |
| `ScrollBarFit.cpp` | Notepad sizes its scrollbars for its own layout and sets them again at every layout pass. A synchronous property-changed callback adds the difference to both the viewport and the content. |
| `ScrollBarHover.cpp` | Sets WinUI's 0.4 s scrollbar expand delay to zero by editing the template's storyboards. |
| `EditorWidth.cpp` | Notepad sizes the tables of formatted Markdown (RTF cells with a fixed `\cellx`) from the client width of the main window, minus the vertical scrollbar and 16 DIP: with the column they went off the right edge. An import hook on `GetClientRect` subtracts the column, only for main windows with the column and only for that computation, recognized by the code after the call (`GetDpiForWindow`, `GetSystemMetricsForDpi(SM_CXVSCROLL)`, `MulDiv(16, dpi, 96)`), not by fixed addresses. When the column width changes, a native layout pass makes Notepad recompute it. |
| `ScrollRangeFix.cpp` | Works around two native `RichEdit` issues: a phantom vertical range when the text fits (fixed with `SetScrollInfo`), and XAML scrollbars that only re-read ranges on `EN_UPDATE` (so one is posted when the ranges change). |

### Robustness

- Every event handler toward the XAML runtime is guarded: no exception leaves the module's code.
- **Exit** (tray menu or `--exit`, which the installer uses too) leaves `tray-exited.txt` in the data folder.
  The module watches the folder: every feature turns off (the closed-tabs history stays), then
  `ModCore::TryUnload` takes everything out and the DLL leaves with `FreeLibraryAndExitThread`:
  1. On each window's thread (`TeardownThread`): every feature detached (`Detach(restore)`), windows and parts
     forgotten.
  2. `discovery::Uninstall` and `glass::Uninstall` put the original vtable and import entries back (only if they
     are still ours); `pin::Uninstall` removes the subclasses from the editor windows, each from its own thread.
  3. Nobody inside our code: `lifetime::Calls()` counts the calls in progress in our subclasses, hooks and window
     procedures (a modal loop of Notepad, such as dragging the window, keeps one on the stack); then one turn of
     each window thread's message loop and a margin.
  4. The C++/WinRT module lock (XAML delegates, queued work) must reach zero, and the window class of the caption
     buttons is unregistered.

  A step that cannot complete is retried at most every 2 s; if the tray starts again first, the module resumes.
  The thread that reopens a closed tab holds its own reference to the DLL until it ends. A missing `settings.ini`
  counts as Exit too (data deleted when uninstalling). The launcher deletes `tray-exited.txt` when it starts,
  after waiting for a module of another version to leave (see [Updates](#updates-updatercpp-updatedialogcpp));
  `--exit --keep-mods` (build and test scripts) exits without it. Updates take effect without restarting Notepad.
- **Work never nested in our own code** (`ThreadWork` in `ModCore.cpp`). The dispatcher can run a queued job while
  the window thread waits inside our code (for example in `SetWindowPos` on an editor window, which belongs to
  another thread). Detaching a window there destroyed the layout under `RestoreChildren` (a crash found while
  testing the unload). Before running, each job of the module walks its own stack (`RtlCaptureStackBackTrace`): if
  the module appears below the current call, the job runs again 100 ms later from the message loop.
- `TreeDump.cpp` exports the XAML tree (tray menu › "Esporta albero XAML") to diagnose a Notepad update.

## Languages

The texts the user sees (tray menu, the "Tab color" menu and the color names, tooltips, accessibility names) exist
in English and Italian. `UiItalian()` in `Shared.h` reads `GetUserDefaultUILanguage()` once per process: Italian if
the Windows display language is Italian, English otherwise (changing it requires signing out). `Tr(english,
italian)` picks the text. The XAML markup is written in Italian; in English, the user-facing attribute values are
replaced before `XamlReader::Load`. Logs stay in Italian. The installer chooses its language the same way (Inno
Setup detects the UI language; `ShowLanguageDialog=no`, English first). The test kit finds elements with
`UiName 'english' 'italian'`.

## Data files

All in `%LOCALAPPDATA%\VTabsNotepad`: `settings.ini`, `tab-colors.ini`, `closed-tabs.txt`, `logs\`,
`runtime\`, `update\` while a new version is being installed, and `tray-exited.txt` while the app is closed with Exit. The [README](README.md#privacy) lists what each one contains.

## Build and tests

- `build.ps1` loads the Visual Studio x64 environment, generates the projections and builds with CMake + Ninja
  into `build\bin`. With `-Installer` it makes the setup too.
- `tools\Make-Icon.ps1` draws the app icon, the tray icon on a dark tile, into `src\launcher\VTabsNotepad.ico` (used by the
  executable and the setup) and into the PNGs of the website and the README.
- `tools\Generate-Projections.ps1` runs `cppwinrt.exe` on the Windows SDK and on the metadata (`.winmd`) of the official
  Windows App SDK packages, at fixed versions and with their SHA-256 checked. Public interfaces don't change afterwards, so
  the same code works with the later runtime that Notepad loads. Nothing is read from what is installed on the PC: every
  machine generates the same code.
- `src\mod\NotepadXamlUI.idl` describes the few Notepad interfaces that the module calls: their ids and the position of each
  method. `midlrt.exe` turns it into metadata for `cppwinrt.exe`. If an update of Notepad changes one of them, its id
  changes too: the module doesn't find it, and leaves Notepad as it is.
- The version number is written only in `installer\VTabsNotepad.iss`: CMake reads it from there and puts it into the app and the
  module (`Version.h`).
- `.github\workflows\build.yml` builds the app, the module and the setup on a machine hosted by GitHub, at every push to
  `main` and for every pull request. `tools\Test-Package.ps1` then checks that the three files have the same name, publisher
  and version, and that the app and the module contain no path of the PC that built them.
- `installer\VTabsNotepad.iss` is the Inno Setup script: per-user install, no admin rights, English and Italian.
- `tools\test\Run-Tests.ps1` contains the end-to-end tests: real Notepad windows, UI Automation, and
  `VTabsNotepadUiaTool.exe` for context menus. They test the build in `build\bin`: if another copy is running (the
  installed one), the build takes its place and the other one comes back at the end.
- `tools\test\Test-Discovery.ps1` closes the app with Exit and starts it again: everything must leave the open windows and
  come back exactly where it was. With `-NoUia` (`dev-nouia.txt` in the data folder) as if UI Automation didn't answer.
- `tools\test\Test-Update.ps1` tests the updates, from the window to the installation, with a local server.
