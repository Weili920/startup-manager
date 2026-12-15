# startup-manager

See everything that starts with Windows in one list, and turn things off without deleting them.
The interface is in English or Traditional Chinese: it follows the top of your Windows preferred
languages, or the one you pick in Settings.

- **One exe, nothing installed.** About 360 KB, using the WebView2 that ships with Windows 11.
- **All three places in one list.** The registry's Run keys, the Startup folders, and the
  scheduled tasks that run at sign-in or at startup, each with its program's icon and publisher.
  Windows' own tasks are hidden until you ask for them.
- **Off, not gone.** The switch is the same one Task Manager's Startup apps page uses, so the two
  always agree and you can turn an item back on any time. Tasks use Task Scheduler's own setting.
- **Finds what's left behind.** Items whose program no longer exists are marked, and a filter
  lists just those. Delete them (after a confirmation) to tidy up.
- **Administrator only when needed.** It opens as you and shows everything; items only an
  administrator can change carry a lock, and touching one offers to restart elevated.
- **Nothing goes online.**

## Use

1. Download `startup-manager.exe` from [Releases](../../releases) and put it where it will stay,
   such as `%LOCALAPPDATA%\Programs\StartupManager\`.
2. Run it. Click a row for its details; the switch turns it off or on, and ⋯ has the rest (open
   the program's folder, Properties, copy the command, delete).

Windows SmartScreen may warn about an unknown publisher the first time, because the exe isn't
signed. Click "More info", then "Run anyway".

[docs/PLAN.md](docs/PLAN.md) describes every feature, what is listed and how items are turned off.

To uninstall, delete the exe and the `%LOCALAPPDATA%\StartupManager` folder (settings and window
place). Items you turned off stay off; turn them back on first if you want them back.

**Requirements:** Windows 10 or 11 (x64) with the
[Microsoft Edge WebView2 Runtime](https://developer.microsoft.com/microsoft-edge/webview2/).
Windows 11 already has it.

## How it works

Turning a Run-key or Startup-folder item off writes its `StartupApproved` value in the registry,
which is what Task Manager and Settings › Apps › Startup do: the item stays where it is, and
Windows skips it at sign-in. A scheduled task is disabled in Task Scheduler. Deleting removes the
registry value, the file, or the task for good.

## Build

You need Visual Studio 2022 or later, or just the Build Tools, with the
**Desktop development with C++** workload. Then run:

```powershell
powershell -ExecutionPolicy Bypass -File build.ps1
```

The script downloads the WebView2 SDK from nuget.org into `third_party\` the first time, then
builds `out\startup-manager.exe`. The whole interface is [`src/ui.html`](src/ui.html), embedded in
the exe; [`src/main.cpp`](src/main.cpp) is the window around it and reads and changes the startup
items, with the parts that need no Windows API in [`src/core.h`](src/core.h).

Tests: `node tests/core.test.js` (the page's logic and words) and
`powershell -ExecutionPolicy Bypass -File build.ps1 -Test` (`core.h`: ids, StartupApproved values,
command lines, JSON). GitHub runs both on every push.
