# Changelog

## 1.4.1 — 2026-12-29

- The files of a release are now built by GitHub Actions from the source code in this repository, so anyone can see what
  they are made from. The app works as before.
- The module loaded into Notepad (`VTabsNotepadMod.dll`) now carries the name, the version and the publisher of the app.
- Fixed: the module contained the paths of the source files on the PC that built it.
- New [code signing policy](README.md#code-signing-policy).

## 1.4.0 — 2026-12-29

- The app now **checks for a new version when it starts**. If there is one, a window says what's new and asks.
  **Update now** downloads and installs it: the app restarts by itself, and your Notepad windows stay open.
  **Later** asks again at the next start; until then, the first item of the tray menu is "Update to version …". The
  window doesn't take the keyboard away, and it waits while a program is full screen.
- New tray option **Check for updates at startup**, on by default. The check sends nothing about you or your documents
  (see [Privacy](README.md#privacy)); with the option off, the app makes no connection at all.
- Every release now comes with a signed description of its setup: the app installs an update only if that signature and
  the SHA-256 hash of the file are right.
- Older versions can't offer this update: run the setup by hand, one last time.
- The app's executable now names its publisher and the project's page, and is built with Control Flow Guard and CET.
- Fixed: after an update, the module of the previous version could stay in the open windows until Notepad was closed. The
  app now waits for it to leave, then loads its own.
- After an update or a restart of the app, the vertical tabs come back in the open windows even if Windows' accessibility
  has stopped answering for one of them (a rare Windows bug).

## 1.3.1 — 2026-11-07

- Fixed: in Markdown's **Formatted** view, tables went off the right edge of Notepad by the width of the tab column.
  Notepad sizes the table cells from the width of the whole window; with the column, the editor is narrower than the
  window. Tables now fit the editor, with the same margin as in Notepad without the app, and follow the column when it's
  collapsed or expanded.

## 1.3.0 — 2026-11-07

- **Exit** now removes the app from Notepad completely: the module leaves the open Notepad windows, and nothing of
  the app stays inside Notepad (1.2.3 only switched it off). Starting the app again brings it back into the windows
  already open.
- Updates take effect without closing Notepad: the old module leaves and the new one comes in.
- The module finds Notepad's tab bar, menu bar and scrollbars without XAML diagnostics (the API of Visual Studio's
  Live Visual Tree), which kept the module loaded for good. It now hooks a few public WinUI methods, and puts them
  back when it leaves.

## 1.2.3 — 2026-11-07

- **Exit** in the tray menu now turns everything off in the open Notepad windows right away (the vertical tabs used
  to stay until Notepad was closed). Everything comes back when you start the app again, and the closed-tabs
  history stays. Uninstalling the app does the same.

## 1.2.2 — 2026-11-07

- The active tab in the column shows the unsaved-changes dot instead of the X, like Notepad's own tabs: the X
  appears when the mouse is over the tab, and stays on the active tab when it has no unsaved changes.

## 1.2.1 — 2026-11-07

- Fixed: clicking a line to switch back to Notepad from another app could make the text jump and put the caret,
  or a selection, on another line. Notepad puts its windows back in their original place every time the window
  is activated; the layout now keeps them where they are.
- A plain click on the empty part of the title row activates the window without moving the text. Dragging,
  double-click and right-click work as before.

## 1.2.0 — 2026-11-06

- <kbd>Ctrl</kbd>+<kbd>Shift</kbd>+<kbd>T</kbd>: the reopened tab gets its color back too, like in VTabsExplorer.
- App icon: the tray icon on a dark tile, for the executable, the setup, the website and the README.
- The tray icon tooltip shows only the app name.

## 1.1.0 — 2026-11-06

- The app follows the Windows display language: Italian if Windows is in Italian, English otherwise. This covers
  the tray menu, the "Tab color" menu and its colors, tooltips and accessibility names.
- The setup chooses its language the same way, without asking.
- Documentation and website with English screenshots. The website picks its language from the browser, with
  English as the fallback.

## 1.0.0 — 2026-11-06

First public release.

- Vertical tabs in a column from the top of the window, with the title row hidden and the menu bar next to the
  window buttons. Click, middle-click, drag to reorder, Notepad's own tab menu, collapse to icons, resizable
  width.
- Tab colors (the colors of Chrome's tab groups), saved across restarts.
- "Back to top" button in the editor.
- <kbd>Ctrl</kbd>+<kbd>Shift</kbd>+<kbd>T</kbd> reopens closed tabs in their place, up to 25, also after
  Notepad restarts.
- Mouse wheel without smooth scrolling (optional), scrollbars that expand at once on hover, fixes for two
  Notepad scrollbar glitches.
- The <kbd>Ctrl</kbd>+<kbd>F</kbd> find bar moves with the editor when the column is shown.
- Per-user installer (English and Italian), no administrator rights needed.
