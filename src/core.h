// What Startup Manager knows without calling Windows, so tests/core_test.cpp can check it: where
// each kind of startup item lives, the StartupApproved values that turn items on and off, the ids
// the page names items by, splitting a command line into its program and the rest, and the JSON
// the page gets.
#pragma once

#include <array>
#include <cstdint>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace core {

// ---------- text ----------

// Decimal digits, without the printf family (it would add ~25 KB to the exe).
inline std::wstring Num(uint64_t n) {
  wchar_t buf[24];
  wchar_t* p = buf + 23;
  *p = 0;
  do {
    *--p = wchar_t(L'0' + n % 10);
    n /= 10;
  } while (n);
  return p;
}

// `v` as `digits` upper-case hex digits.
inline std::wstring Hex(uint32_t v, int digits) {
  std::wstring s(digits, L'0');
  for (int i = digits - 1; i >= 0; --i, v >>= 4) s[i] = L"0123456789ABCDEF"[v & 15];
  return s;
}

// A JSON string: quoted, with quotes, backslashes and control characters escaped.
inline std::wstring Json(std::wstring_view s) {
  std::wstring out = L"\"";
  for (const wchar_t c : s) {
    switch (c) {
      case L'"': out += L"\\\""; break;
      case L'\\': out += L"\\\\"; break;
      case L'\n': out += L"\\n"; break;
      case L'\r': out += L"\\r"; break;
      case L'\t': out += L"\\t"; break;
      default:
        if (c < 0x20) out += L"\\u" + Hex(c, 4);
        else out += c;
    }
  }
  return out + L'"';
}

inline const wchar_t* Bool(bool b) { return b ? L"true" : L"false"; }

inline std::wstring Base64(const uint8_t* d, size_t n) {
  static constexpr char k[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
  std::wstring out;
  out.reserve((n + 2) / 3 * 4);
  for (size_t i = 0; i < n; i += 3) {
    const uint32_t v = uint32_t(d[i]) << 16 | (i + 1 < n ? uint32_t(d[i + 1]) << 8 : 0) | (i + 2 < n ? d[i + 2] : 0);
    out += wchar_t(k[v >> 18 & 63]);
    out += wchar_t(k[v >> 12 & 63]);
    out += i + 1 < n ? wchar_t(k[v >> 6 & 63]) : L'=';
    out += i + 2 < n ? wchar_t(k[v & 63]) : L'=';
  }
  return out;
}

// Lower case for A-Z only: enough to compare paths and file names the way they are written.
inline std::wstring Lower(std::wstring_view s) {
  std::wstring out(s);
  for (wchar_t& c : out)
    if (c >= L'A' && c <= L'Z') c = wchar_t(c + 32);
  return out;
}

inline std::wstring_view Trim(std::wstring_view s) {
  const size_t b = s.find_first_not_of(L" \t");
  if (b == std::wstring_view::npos) return {};
  return s.substr(b, s.find_last_not_of(L" \t") - b + 1);
}

// "C:\x\y.exe" -> "y.exe".
inline std::wstring_view FileName(std::wstring_view path) {
  const size_t slash = path.find_last_of(L"\\/");
  return slash == std::wstring_view::npos ? path : path.substr(slash + 1);
}

// A drive path ("C:\...") or a network one ("\\server\..."): one that doesn't depend on a search.
inline bool IsAbsolute(std::wstring_view p) {
  return (p.size() >= 3 && p[1] == L':' && (p[2] == L'\\' || p[2] == L'/')) || p.starts_with(L"\\\\");
}

// ---------- where startup items live ----------

enum class Src { RunUser, RunMachine, RunMachine32, FolderUser, FolderCommon, Task };

struct SrcInfo {
  Src src;
  const wchar_t* id;        // what item ids and the page call it
  bool machine;             // HKLM or every user's folder: only an administrator can change it
  const wchar_t* key;       // a Run key, under HKCU or HKLM; null for the rest
  const wchar_t* approved;  // the StartupApproved key with its items' on/off values; null for tasks
};

// Task Manager's Startup apps page and Settings › Apps › Startup read and write these values.
#define CORE_APPROVED L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\StartupApproved\\"
inline constexpr SrcInfo kSources[] = {
    {Src::RunUser, L"run-user", false, L"Software\\Microsoft\\Windows\\CurrentVersion\\Run", CORE_APPROVED L"Run"},
    {Src::RunMachine, L"run-machine", true, L"Software\\Microsoft\\Windows\\CurrentVersion\\Run", CORE_APPROVED L"Run"},
    {Src::RunMachine32, L"run-machine32", true, L"Software\\WOW6432Node\\Microsoft\\Windows\\CurrentVersion\\Run",
     CORE_APPROVED L"Run32"},
    {Src::FolderUser, L"folder-user", false, nullptr, CORE_APPROVED L"StartupFolder"},
    {Src::FolderCommon, L"folder-common", true, nullptr, CORE_APPROVED L"StartupFolder"},
    {Src::Task, L"task", false, nullptr, nullptr},
};
#undef CORE_APPROVED

inline const SrcInfo& Info(Src s) { return kSources[int(s)]; }
inline bool IsRun(const SrcInfo& s) { return s.key != nullptr; }
inline bool IsFolder(const SrcInfo& s) { return s.src == Src::FolderUser || s.src == Src::FolderCommon; }

// ---------- ids: "<source>:<name>" ----------
// The name is the Run value's name, the file's name in the startup folder, or the task's full path.

inline std::wstring MakeId(const SrcInfo& s, std::wstring_view name) { return std::wstring(s.id) + L':' + std::wstring(name); }

// The source and name in `id`, or null if it names nothing that could be there: a file name with a
// folder in it, a task path not starting at the root.
inline const SrcInfo* ParseId(std::wstring_view id, std::wstring& name) {
  const size_t colon = id.find(L':');
  if (colon == std::wstring_view::npos) return nullptr;
  for (const SrcInfo& s : kSources) {
    if (id.substr(0, colon) != s.id) continue;
    const std::wstring_view n = id.substr(colon + 1);
    if (n.empty()) return nullptr;
    if (IsFolder(s) && (n.find_first_of(L"\\/") != std::wstring_view::npos || n == L"." || n == L"..")) return nullptr;
    if (s.src == Src::Task && (n[0] != L'\\' || n.size() < 2)) return nullptr;
    name = n;
    return &s;
  }
  return nullptr;
}

// "\Vendor\Update/Check" -> "Update/Check": only a backslash separates task folders.
inline std::wstring TaskName(std::wstring_view path) {
  const size_t slash = path.find_last_of(L'\\');
  return std::wstring(slash == std::wstring_view::npos ? path : path.substr(slash + 1));
}

// What the list shows as an item's name: a shortcut without ".lnk", a task without its folder.
inline std::wstring TitleFor(const SrcInfo& s, std::wstring_view name) {
  if (s.src == Src::Task) return TaskName(name);
  if (IsFolder(s) && name.size() > 4 && Lower(name.substr(name.size() - 4)) == L".lnk")
    return std::wstring(name.substr(0, name.size() - 4));
  return std::wstring(name);
}

// "\Microsoft\Windows\X\Y" -> "\Microsoft\Windows\X"; "\Y" -> "\".
inline std::wstring TaskFolder(std::wstring_view path) {
  const size_t slash = path.find_last_of(L'\\');
  return slash == std::wstring_view::npos || slash == 0 ? L"\\" : std::wstring(path.substr(0, slash));
}

// Windows' own tasks: everything under \Microsoft\, hidden unless the page asks for them.
inline bool IsWindowsTask(std::wstring_view path) { return Lower(path.substr(0, 11)) == L"\\microsoft\\"; }

// ---------- StartupApproved values ----------
// 12 bytes: the first is even while the item is on (02, or 06 from some installers) and odd while
// it is off (03); when off, bytes 4-11 are the FILETIME it was turned off. No value means on.

inline bool ApprovedOn(const uint8_t* d, size_t n) { return n == 0 || !(d[0] & 1); }

// When it was turned off, as a FILETIME; 0 if on or not known.
inline uint64_t ApprovedSince(const uint8_t* d, size_t n) {
  if (n < 12 || !(d[0] & 1)) return 0;
  uint64_t ft = 0;
  for (int i = 11; i >= 4; --i) ft = ft << 8 | d[i];
  return ft;
}

// What Task Manager writes: 02 and zeros for on; 03 and the time for off.
inline std::array<uint8_t, 12> ApprovedValue(bool on, uint64_t nowFileTime) {
  std::array<uint8_t, 12> v{};
  v[0] = on ? 2 : 3;
  if (!on)
    for (int i = 0; i < 8; ++i) v[4 + i] = uint8_t(nowFileTime >> (8 * i));
  return v;
}

// A FILETIME (100 ns steps since 1601) as JavaScript's milliseconds since 1970; 0 for none.
inline uint64_t UnixMs(uint64_t ft) {
  constexpr uint64_t k1970 = 116444736000000000ull;
  return ft > k1970 ? (ft - k1970) / 10000 : 0;
}

// ---------- command lines ----------

struct Command {
  std::wstring exe, args;
};

// The program a command line starts and what follows it, read the way CreateProcess does: a
// quoted path; else the shortest run of words that names a file (as is, or with ".exe" added);
// else up to the first word ending in ".exe"; else the first word. `isFile` says whether a path is
// a file that exists.
inline Command SplitCommand(std::wstring_view cmd, const std::function<bool(const std::wstring&)>& isFile) {
  cmd = Trim(cmd);
  if (cmd.empty()) return {};
  const auto after = [&](size_t at) { return at >= cmd.size() ? std::wstring() : std::wstring(Trim(cmd.substr(at))); };
  if (cmd[0] == L'"') {
    const size_t q = cmd.find(L'"', 1);
    if (q == std::wstring_view::npos) return {std::wstring(cmd.substr(1)), L""};
    return {std::wstring(cmd.substr(1, q - 1)), after(q + 1)};
  }
  for (size_t sp = cmd.find(L' ');; sp = cmd.find(L' ', sp + 1)) {
    const std::wstring head(cmd.substr(0, sp));
    if (isFile(head)) return {head, after(sp)};
    if (FileName(head).find(L'.') == std::wstring_view::npos && isFile(head + L".exe")) return {head + L".exe", after(sp)};
    if (sp == std::wstring_view::npos) break;
  }
  const std::wstring low = Lower(cmd);
  for (size_t at = low.find(L".exe"); at != std::wstring::npos; at = low.find(L".exe", at + 1)) {
    const size_t end = at + 4;
    if (end == low.size() || low[end] == L' ') return {std::wstring(cmd.substr(0, end)), after(end)};
  }
  const size_t sp = cmd.find(L' ');
  return {std::wstring(cmd.substr(0, sp)), after(sp)};
}

inline bool IsRundll32(std::wstring_view exe) {
  const std::wstring name = Lower(FileName(exe));
  return name == L"rundll32.exe" || name == L"rundll32";
}

// The DLL in rundll32's arguments ("/d shell32.dll,Control_RunDLL x" -> "shell32.dll"): the file
// such an item really depends on.
inline std::wstring Rundll32Dll(std::wstring_view args) {
  args = Trim(args);
  while (!args.empty() && args[0] == L'/') {  // switches such as /d
    const size_t sp = args.find(L' ');
    args = sp == std::wstring_view::npos ? std::wstring_view() : Trim(args.substr(sp));
  }
  if (args.empty()) return {};
  if (args[0] == L'"') {
    const size_t q = args.find(L'"', 1);
    return std::wstring(args.substr(1, q == std::wstring_view::npos ? std::wstring_view::npos : q - 1));
  }
  return std::wstring(Trim(args.substr(0, args.find(L','))));
}

// ---------- the list the page gets ----------

struct Item {
  const SrcInfo* src = nullptr;
  std::wstring name;    // see ParseId
  std::wstring title;   // TitleFor
  std::wstring cmd;     // the command as written; for a COM task, its class id
  bool com = false;     // a task whose action is a COM handler, not a program
  std::wstring file;    // the program (or DLL) it runs, as a full path; empty if not known
  bool missing = false; // `file` names nothing
  bool on = true;
  bool lock = false;    // this process can't change it
  uint64_t since = 0;   // turned off at, ms since 1970; 0 if on or not known
  std::wstring loc;     // the key, folder, or task folder it is in
  std::wstring pub, desc;  // `file`'s CompanyName and FileDescription
  int icon = -1;        // `file`'s icon: an index in the list's icons
  std::wstring trigger; // tasks: "logon" or "boot"
  std::wstring user;    // tasks: the one user whose sign-in starts it; empty for anyone's
  std::wstring about;   // tasks: their description
  bool windows = false; // tasks: one of Windows' own (IsWindowsTask)
  std::wstring shortcut;  // startup-folder items: the file's full path, whose icon is the item's (not sent)
};

inline std::wstring ItemJson(const Item& it) {
  std::wstring j = L"{\"id\":" + Json(MakeId(*it.src, it.name)) + L",\"src\":\"" + it.src->id + L"\",\"name\":" +
                   Json(it.name) + L",\"title\":" + Json(it.title) + L",\"cmd\":" + Json(it.cmd) + L",\"com\":" +
                   Bool(it.com) + L",\"file\":" + Json(it.file) + L",\"missing\":" + Bool(it.missing) + L",\"on\":" +
                   Bool(it.on) + L",\"lock\":" + Bool(it.lock) + L",\"since\":" + Num(it.since) + L",\"loc\":" +
                   Json(it.loc) + L",\"pub\":" + Json(it.pub) + L",\"desc\":" + Json(it.desc) + L",\"icon\":";
  j += it.icon < 0 ? L"-1" : Num(unsigned(it.icon));
  if (it.src->src == Src::Task)
    j += L",\"trigger\":" + Json(it.trigger) + L",\"user\":" + Json(it.user) + L",\"about\":" + Json(it.about) +
         L",\"windows\":" + Bool(it.windows);
  return j + L'}';
}

// {type: 'items', admin, icons: [data URL...], items: [...]}
inline std::wstring ListJson(const std::vector<Item>& items, const std::vector<std::wstring>& icons, bool admin) {
  std::wstring j = L"{\"type\":\"items\",\"admin\":" + std::wstring(Bool(admin)) + L",\"icons\":[";
  for (size_t i = 0; i < icons.size(); ++i) j += (i ? L"," : L"") + Json(icons[i]);
  j += L"],\"items\":[";
  for (size_t i = 0; i < items.size(); ++i) j += (i ? L"," : L"") + ItemJson(items[i]);
  return j + L"]}";
}

}  // namespace core
