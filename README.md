# <img src="docs/assets/icon-128.png" alt="" width="40" height="40"> Vertical Tabs for Notepad

**Chrome-style vertical tabs for the Windows 11 Notepad**, plus tab colors, a "back to top" button and
<kbd>Ctrl</kbd>+<kbd>Shift</kbd>+<kbd>T</kbd> to reopen closed tabs.

**English** · [Italiano](README.it.md) · [Website](https://lucasorvillo.github.io/vertical-tabs-notepad/) ·
[Download](https://github.com/LucaSorvillo/vertical-tabs-notepad/releases/latest)

![Notepad with the tabs in a column on the left](docs/assets/notepad-hero.png)

VTabsNotepad is a small tray app for the Notepad that comes with Windows 11. It doesn't patch or replace
Notepad. While the app runs, it loads a module into Notepad that moves the tabs into a column on the left.
Under the hood they are still Notepad's own tabs, menus and commands, so saving, closing and session restore
keep working as usual.

> [!NOTE]
> The app speaks the language of Windows: Italian if the Windows display language is Italian, English
> otherwise. The setup does the same.

## Features

### Vertical tabs

![Switching and reordering tabs](docs/assets/notepad-tabs.gif)

- **A column from the top of the window**, like the vertical tabs in Chrome and Edge. The empty title row
  is hidden: the menu bar moves up next to the window buttons, and the window buttons are as tall as the menu
  row.
- **Same look as Notepad's tabs**: font, size and colors come from the native tabs, with the Mica background
  of the title bar. Follows the light and dark theme.
- **Click** to switch (the keyboard goes back to the text), **middle-click** or **X** to close, **+** for a new
  tab.
- **Drag to reorder.** Notepad's real tabs move too, so the order is kept in Notepad's session. The list
  scrolls near its edges, and <kbd>Esc</kbd> cancels.
- **Right-click**: Notepad's own tab menu (new tab, close, close others, close to the right), plus
  **Tab color**.
- **Collapse** to icons with the button at the top. **Resize** by dragging the divider (double-click resets
  it). Width and state apply to all windows.

| Tab colors | Collapsed |
| --- | --- |
| ![The "Tab color" menu](docs/assets/notepad-tab-color.png) | ![Collapsed panel with one icon per tab](docs/assets/notepad-collapse.gif) |

**Tab colors** are the colors of Chrome's tab groups: grey, blue, red, yellow, green, pink, purple, cyan
and orange. The whole row gets a light tint, and the active tab gets a colored bar. Colors are saved and come
back after Notepad restarts.

### Back to top

![The back-to-top button](docs/assets/notepad-back-to-top.gif)

When you scroll down a document, a round button with an arrow fades in at the bottom right of the editor.
One click scrolls back to the top and returns the keyboard to the text. Each tab keeps its own position.

### Reopen closed tabs (<kbd>Ctrl</kbd>+<kbd>Shift</kbd>+<kbd>T</kbd>)

![Closing a tab and reopening it](docs/assets/notepad-reopen.gif)

Like in a browser: the tab you closed by mistake comes back **in its place**, with its color, and
becomes the active tab.
Press again to go further back, up to the last 25 tabs. Like in Chrome, the history survives closing the
window or Notepad.

It works for saved files. Only the path and the position of each tab are stored, never the content. A tab
that was never saved can't be reopened: for those, Notepad already asks whether to save when you close them.
The shortcut is taken only while a Notepad window is active, so other apps (your browser, for example) keep
it.

### Scrolling details

- **No smooth scrolling** (on by default, can be turned off): the mouse wheel moves the text right away, line
  by line, without Notepad's animation.
- **Scrollbars expand as soon as you hover** them, without the usual short delay.
- **Fixes for two Notepad scrollbar glitches**: a vertical scrollbar that appears when the text fits, and
  scroll ranges that stay outdated until the first scroll.

## Requirements

- Windows 11, 64-bit (x64).
- The Notepad with tabs, from the Microsoft Store (`Microsoft.WindowsNotepad`).
- Developed and tested on Windows 11 26H2 (build 26300) with Notepad 11.2609. The app relies on Notepad's
  internal user interface, so a future Notepad update may break some features. See [Limitations](#limitations).

## Installation

1. Download `VTabsNotepad-<version>-setup.exe` from the
   [latest release](https://github.com/LucaSorvillo/vertical-tabs-notepad/releases/latest).
2. Run it. No administrator rights are needed: it installs into `%LOCALAPPDATA%\Programs\VTabsNotepad`.
   Like the app, the setup follows the Windows language (Italian or English).
3. The app starts in the notification area (tray) and adds the vertical tabs to Notepad, including windows
   that are already open.

> [!IMPORTANT]
> The installer isn't code-signed yet ([code signing policy](#code-signing-policy)), so Windows SmartScreen may show
> "Windows protected your PC". Click **More info** › **Run anyway**. The app loads a module into Notepad: some security
> software may flag that behavior. The source code is all here: GitHub builds the files of every release from it, and you
> can build them yourself.

## Updates

![The window that offers a new version](docs/assets/notepad-update.png)

When the app starts, it checks whether there is a new version. If there is one, a window says what's new and asks:

- **Update now** downloads the new version (about 2.5 MB) and installs it. The app restarts by itself, and a
  notification confirms the version. Your Notepad windows stay open: the vertical tabs go away for a few
  seconds, then come back.
- **Later** (or the X) closes the window. The app asks again the next time it starts. Until then, the first item of
  the tray menu is **Update to version …**.

The window doesn't take the keyboard away from what you are doing, and it waits while a program is full screen. If you
don't want the check, turn off **Check for updates at startup** in the tray menu.

An update runs only if it is the published one: every release comes with a signed description of its setup, and the app
checks that signature and the SHA-256 hash of the file before starting it.

Versions up to 1.3.1 don't have the check. Update them by hand, one last time: run the setup of the
[latest release](https://github.com/LucaSorvillo/vertical-tabs-notepad/releases/latest) over them.

## Usage

Everything is in the tray menu (right-click the icon):

![Tray menu](docs/assets/notepad-tray-menu.png)

| Menu item | Default |
| --- | --- |
| Update to version … | (when there is a new one) |
| Vertical tabs | on |
| Back-to-top button | on |
| Reopen closed tabs with Ctrl+Shift+T | on |
| Turn off smooth scrolling | on |
| Start with Windows | as chosen in the setup |
| Check for updates at startup | on |
| Open settings and log folder | |
| Export XAML tree (diagnostics) | |
| Exit | |

**Export XAML tree** saves the structure of Notepad's interface to the log folder: useful when you report a
problem after a Notepad update.

Turning off the vertical tabs brings back Notepad's normal tab strip right away. **Exit** removes the app from
every open Notepad window: the module unloads and nothing of it stays inside Notepad. It all comes back when you
start the app again, also in the windows already open.

## Privacy

- The app sends nothing about you, your documents or your tabs: no telemetry, no accounts. It uses the network only for
  updates: when it starts, it asks GitHub for the latest version, telling it just the app's name and version, and it
  downloads the setup if you choose **Update now**. As with any download, GitHub sees your IP address. You can turn
  the check off in the tray menu; then the app makes no connection at all.
- It never reads or stores the content of your documents.
- Everything stays in `%LOCALAPPDATA%\VTabsNotepad`:
  - `settings.ini`: the tray menu options and the column width.
  - `tab-colors.ini`: tab colors, by Notepad's internal tab id.
  - `closed-tabs.txt`: path, position and color of the last 25 closed tabs (saved files only).
  - `logs\`: a diagnostic log, which can contain file names. Have a look before sharing it in an issue.
  - `runtime\`: a copy of the module loaded into Notepad, so the app can be updated while Notepad is open.
  - `update\`: the setup of a new version, only while it is being downloaded and installed.
  - `tray-exited.txt`: there only while the app is closed with **Exit**, so the module knows to leave the open
    Notepad windows.

## Code signing policy

The releases aren't code-signed yet. The plan is to have them signed by the SignPath Foundation, which does it for free for
open source projects. If the project is accepted: Free code signing provided by [SignPath.io](https://signpath.io/),
certificate by [SignPath Foundation](https://signpath.org/).

- **What gets signed**: the app, its module and the setup, and only the ones that
  [GitHub Actions](https://github.com/LucaSorvillo/vertical-tabs-notepad/actions/workflows/build.yml)
  builds from the source code in this repository. The files of every release since 1.4.1 are built that way.
- **Committer, reviewer and approver**: [LucaSorvillo](https://github.com/LucaSorvillo). Changes proposed by others are
  reviewed before they are merged, and every release is approved by hand before it is signed.
- **Privacy**: see [Privacy](#privacy). The only connection the app makes is the update check described there, which you
  can turn off.

## How it works

`VTabsNotepad.exe` stays in the tray, watches for Notepad processes and loads `VTabsNotepadMod.dll` into
them (`CreateRemoteThread` + `LoadLibraryW`). Inside Notepad, the module finds the WinUI 3 interface by hooking
a few public methods of the controls Notepad uses (its tab bar, menu bar and scrollbars), plus a UI Automation
search for the windows already open. It finds Notepad's `TabsBar` (its public metadata ships with Notepad, in
`NotepadXamlUI.winmd`) and builds the column in its own XAML island. On **Exit** it puts everything back and
unloads. The column is bound to Notepad's tab data and drives Notepad's own commands.

The original tab strip stays alive but hidden, so closing a tab still goes through Notepad's "Save changes?"
dialog. The module moves Notepad's child windows to make room for the column and hides the title row. It also
draws its own window buttons and adjusts the scrollbars, the glass area of the window and the width Notepad uses for
the tables of formatted Markdown.

The details are in [ARCHITECTURE.md](ARCHITECTURE.md). The full development notes (in Italian) are in
[DESIGN-NOTES.it.md](DESIGN-NOTES.it.md).

## Building from source

You need:

- Windows 11 x64.
- Visual Studio 2022 or later with **Desktop development with C++**: MSVC x64, Windows SDK with C++/WinRT,
  CMake and Ninja (all included in the workload).
- [Inno Setup 6](https://jrsoftware.org/isinfo.php), only for the installer.

```powershell
.\build.ps1                     # Release build in build\bin
.\build.ps1 -Config Debug       # debug build
.\build.ps1 -Clean              # rebuild everything, projections included
.\build.ps1 -Installer          # Release build, plus the installer in dist\
```

The first build downloads the official Windows App SDK and WebView2 packages from nuget.org (about 100 MB), checks their
SHA-256 and keeps only their metadata (`.winmd`), from which it generates the C++/WinRT projections. The few Notepad
interfaces that the module uses are described in [`NotepadXamlUI.idl`](src/mod/NotepadXamlUI.idl). No Microsoft file is
copied into the repository. [GitHub Actions](.github/workflows/build.yml) builds every change in the same way.

A copy you build yourself doesn't check for updates and has no such option in its menu: only an installed one does.

`tools\test\Run-Tests.ps1` runs the automated tests. They drive real Notepad windows with UI Automation, so
run them on a PC where Notepad windows can be opened and closed.

## Uninstall

**Settings** › **Apps** › **Installed apps** › **Vertical Tabs for Notepad** › **Uninstall**. The
uninstaller closes the tray app, so open Notepad windows go back to the normal tabs right away, and asks
whether to delete the settings and saved data too.

## Limitations

- The app depends on how Notepad's interface is built inside. An update of Notepad can change it. If something
  looks wrong, turn the feature off from the tray menu, and please
  [open an issue](https://github.com/LucaSorvillo/vertical-tabs-notepad/issues) with your Notepad version.
- x64 only.

## Related

[Vertical Tabs for File Explorer](https://github.com/LucaSorvillo/vertical-tabs-explorer): the same
vertical tabs for File Explorer, with session restore and a Chrome-like folders bar.

## License

[MIT](LICENSE). This project isn't affiliated with or endorsed by Microsoft. Windows and Notepad are
trademarks of Microsoft Corporation.
