# Startup Manager — plan

See everything that starts with Windows in one list: the registry's Run keys, the Startup
folders, and the scheduled tasks that run at sign-in or at startup. Turn items off without
deleting them (the same switch Task Manager uses), spot the ones whose program is gone, and
delete what's left behind.

## v0.1 (2026-12-15)

### What it lists
- **Registry, Run keys**: `HKCU\Software\Microsoft\Windows\CurrentVersion\Run` (this user),
  `HKLM\Software\Microsoft\Windows\CurrentVersion\Run` (all users) and
  `HKLM\Software\WOW6432Node\Microsoft\Windows\CurrentVersion\Run` (all users, 32-bit). Every
  string value with a name is an item.
- **Startup folders**: the user's (`%APPDATA%\Microsoft\Windows\Start Menu\Programs\Startup`) and
  every user's (`%ProgramData%\...\Startup`). Every file but `desktop.ini`; a shortcut shows its
  target and arguments, and its name without `.lnk`.
- **Scheduled tasks** with a trigger at sign-in or at startup, hidden tasks included, from every
  task folder. A task is shown with its first action that runs a program (or a COM handler). Tasks
  under `\Microsoft\` are Windows' own: hidden unless **Show Windows tasks (N)** is ticked in the
  tasks' heading (saved).
- Not listed (v0.1): RunOnce keys, services, Store apps' startup tasks, Winlogon and other places
  Windows reads at startup.
- Each item shows its program's icon (the shortcut's own for a shortcut), its name, its command,
  the program's publisher (CompanyName), and whose it is: This user, All users, All users, 32-bit;
  for a task, when: At sign-in, At *user*'s sign-in (a trigger for one user), At startup.
- The program is found the way Windows does: a quoted path; an unquoted one the way CreateProcess
  reads it (the shortest run of words that names a file, `.exe` added if needed); a bare name
  through the system folders and PATH. For `rundll32` the item's program is the DLL it loads.
  Environment variables are expanded. For a 32-bit Run item, `System32` is looked for in
  `SysWOW64` as well.
- Read on a thread of its own, about half a second with Windows' tasks; icons and version
  information are kept between reads.

### Turning items off and on
- The switch on each row. Run-key and Startup-folder items use the `StartupApproved` values that
  Task Manager's Startup apps page and Settings › Apps › Startup use, so all three agree:
  `HKCU|HKLM\Software\Microsoft\Windows\CurrentVersion\Explorer\StartupApproved\Run`, `Run32` (the
  32-bit key) and `StartupFolder`, a REG_BINARY of 12 bytes per item. Off writes `03 00 00 00` and
  the time it was turned off (a FILETIME); on writes `02` and zeros. An item with no value is on; an
  even first byte (02, 06) is on, an odd one off.
- Tasks are turned off and on with the task's own Enabled setting, as in Task Scheduler.
- The switch moves at once; the list is read again to confirm. An item that is no longer there
  isn't given a value (the change fails with "not found").
- An item turned off shows when, in its details.

### Deleting
- **Delete…** in the row's ⋯ menu, its right-click menu, or its details. It asks first, naming
  what goes: the registry key the value is in, the file's full path, or the task. Deleting can't be
  undone; the dialog suggests turning the item off instead (unless its program is missing).
- A Run value or Startup-folder file goes with its `StartupApproved` value. A task is deleted from
  Task Scheduler.

### Administrator rights
- The app runs as the user. Items it can't change get a lock and a dimmed switch: the all-users Run
  keys and Startup folder, and tasks whose security descriptor doesn't let this user write (checked
  with AccessCheck against the process's token, which, not elevated, doesn't count the
  Administrators group). Tasks the user registered, such as many apps' sign-in tasks, aren't locked.
- While any shown item is locked, a bar under the toolbar says so, with **Restart as
  administrator**. Clicking a locked switch or Delete asks the same: Windows' UAC prompt, then the
  app opens again elevated where it was and this window closes.
- Elevated, the toolbar says Administrator and the title ends in "(Administrator)". A task Windows
  doesn't let even an administrator change stays locked: its switch says so.
- Known limit: elevating with a different administrator account (a standard user typing an admin's
  password) shows that account's "This user" items, not the user's.

### Missing programs
- An item whose program is a full path to nothing gets a red warning icon and a "Not found" tag.
  Bare names that aren't found, URLs and COM handlers are never called missing.
- The **Missing** filter lists them with a note: they do nothing at startup, and are usually left
  behind by uninstalled apps.

### The list
- Three groups in this order: Registry (Run keys), Startup folders, Scheduled tasks, each with its
  count, sorted by name (case-insensitive, numbers in order). An empty group says "Nothing here".
- Filters at the top: All, Enabled, Disabled, Missing, each with how many (of the items shown:
  Windows' tasks count only when shown). With a filter or a search, groups with nothing are left out.
- **Search** (Ctrl+F): every word must appear in the item's name, command, program path, publisher
  or description, in any case. Esc empties it.
- **Click a row** (or Enter on it) to show its details: command, program (with "not found"), its
  description and publisher, whose it is or when it runs, where it is (registry key, folder, or
  Task Scheduler › folder), a task's description, when it was turned off. Buttons: Open file
  location, Properties, Show in Startup folder (Startup-folder items), Copy command, Delete….
- **⋯** or a right click (or the Menu key / Shift+F10 on a row) opens the same actions as a menu;
  arrow keys move in it, Esc closes it.
- **Refresh** (F5) reads everything again; the list keeps its place, the open details and the focus.
- A change that fails shows why in a notice at the bottom (Windows' own words), with Restart as
  administrator when access was denied.

### Settings (⚙)
- Theme: Use system setting (default), Dark, Light. Language: Use system setting (default),
  English, 繁體中文. Both apply at once. A note on what turning off does, and the version.

### Language
- English or Traditional Chinese: everything the app says. Use system setting takes the top of
  Windows' preferred languages (Settings › Time & language › Language & region), not the display
  language: Traditional Chinese for zh-Hant, zh-TW, zh-HK, zh-MO; English for anything else. Error
  messages are Windows' own, in that language if Windows has it.
- The app's name follows the language: Startup Manager / 開機啟動管理. The exe's FileDescription
  stays Startup Manager.

### App shell
- Browser behavior is off: no browser shortcuts, DevTools, zoom, swipe navigation, autofill,
  dropped files, or the browser's right-click menu outside text fields.
- The first launch opens the window centered at 1040×720 (shrunk to fit the screen); later ones
  where it was closed. Minimum 640×420. Narrow windows drop the publisher column, then the
  whose/when column. The title bar follows the theme.
- If the page's process dies, the page loads again with the last list.
- Nothing goes online.
- Data in `%LOCALAPPDATA%\StartupManager`: `settings.json` (the page's settings), `window.bin`
  (window place, the title bar's colors and the language setting), WebView2's `EBWebView\`, and
  `Admin\EBWebView\` for the elevated copy (WebView2 can't share a folder with the copy that just
  closed). Nothing is written next to the exe.

### Messages between the page and the app
- The page sends strings: a verb, then its fields on separate lines.
  - `ready`; `state\n<settings json>`; `list`; `set\n<id>\n<1|0>`; `delete\n<id>`;
    `open\n<path>` (a folder opens, a file's folder opens with it selected); `properties\n<path>`;
    `copy\n<text>`; `elevate`; `title\n<text>`; `lang\n<auto|en|zh-TW>`; `theme\n<dark|light>\n#rrggbb`.
  - An item's id is `<source>:<name>`: source `run-user`, `run-machine`, `run-machine32`,
    `folder-user`, `folder-common` or `task`; name the value's name, the file's name, or the task's
    full path.
- From the app:
  - `{type: 'init', version, winLang, state, admin}` (`winLang`: `en` or `zh-TW`).
  - `{type: 'items', admin, icons: [PNG data URL], items: [{id, src, name, title, cmd, com, file,
    missing, on, lock, since, loc, pub, desc, icon}]}`, tasks also `{trigger: 'logon'|'boot', user,
    about, windows}`. `com`: `cmd` is a COM class id; `file`: the program's full path, '' if not
    known; `since`: turned off at, ms since 1970 (0: on or unknown); `loc`: the key, folder or task
    folder; `icon`: an index in `icons`, -1 for none. Sent after `ready` and after every change.
  - `{type: 'done', id, op}` and `{type: 'failed', id, op, error, denied}` (`op`: on, off, delete)
    answer `set` and `delete`, before the new list.
