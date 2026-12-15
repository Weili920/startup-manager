// Startup Manager: one Win32 window hosting one WebView2 that shows src/ui.html (resource 2 in
// res/app.rc). The page draws everything. This file makes the window, keeps the view behaving like
// an app rather than a browser, and does what a page can't do on its own:
// - list what starts with Windows, on a thread of its own: the Run keys, the startup folders and
//   the scheduled tasks that start at sign-in or at boot, each with its program's icon and
//   publisher and whether that program is still there (core.h has what needs no Windows API);
// - turn items off and on the way Task Manager does, and delete them;
// - open a program's folder, show its Properties, copy text, restart as administrator;
// - keep the settings (written by the page) and the window's place in %LOCALAPPDATA%\StartupManager;
// - say its own words in the page's language, and tell the page Windows' choice.
// Every request from the page is handled through kRequestMsg, outside the WebView2 callback, since
// a modal dialog inside that callback can hang the view; this also keeps requests in order.
#define NOMINMAX
#include <windows.h>
#include <commctrl.h>
#include <commoncontrols.h>
#include <dwmapi.h>
#include <sddl.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shlwapi.h>
#include <shobjidl.h>
#include <taskschd.h>
#include <wincodec.h>
#include <wrl.h>

#include <algorithm>
#include <initializer_list>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "WebView2.h"
#include "WebView2EnvironmentOptions.h"
#include "core.h"
#include "version.h"

using Microsoft::WRL::Callback;
using Microsoft::WRL::ComPtr;
using Microsoft::WRL::Make;
using core::Json;

namespace {

constexpr wchar_t kClass[] = L"Weili920.StartupManager";
constexpr int kUiResource = 2;  // res/app.rc
// The page's --chrome color in each theme (src/ui.html), shown before the page first paints.
constexpr COLORREF kDarkChrome = RGB(0x17, 0x19, 0x1e), kLightChrome = RGB(0xee, 0xf0, 0xf3);
// Client sizes in CSS pixels: on first opening, and the smallest allowed.
constexpr int kStartW = 1040, kStartH = 720, kMinW = 640, kMinH = 420;
constexpr UINT kRequestMsg = WM_APP + 1;  // lParam: new std::wstring, a message from the page
constexpr UINT kListMsg = WM_APP + 2;     // lParam: new std::wstring, the list thread's JSON

// What this file says itself, in each UI language (src/ui.html's WORDS has the page's). {1}: what
// Fill puts in.
struct Words {
  const wchar_t* lang;  // as the page names it
  LANGID langId;        // for Windows' own error messages
  const wchar_t *appName, *needRuntime, *noWebView, *error;
};
constexpr Words kEnglish{
    L"en", MAKELANGID(LANG_ENGLISH, SUBLANG_ENGLISH_US), L"Startup Manager",
    L"Startup Manager needs the Microsoft Edge WebView2 Runtime (built into Windows 11). Install it, then open Startup "
    L"Manager again.",
    L"WebView2 couldn't start.", L"Error {1}"};
constexpr Words kChinese{
    L"zh-TW", MAKELANGID(LANG_CHINESE, SUBLANG_CHINESE_TRADITIONAL), L"開機啟動管理",  // 0x0404
    L"這個程式需要 Microsoft Edge WebView2 Runtime（Windows 11 已內建）。請先安裝，再重新開啟。", L"WebView2 無法啟動。",
    L"錯誤 {1}"};

struct Saved {  // window.bin
  WINDOWPLACEMENT place;
  COLORREF chrome;
  BOOL dark;
  wchar_t lang[8];  // the page's language setting: auto, en or zh-TW
};

HWND g_hwnd = nullptr;
HBRUSH g_brush = nullptr;
ComPtr<ICoreWebView2Controller> g_ctl;
ComPtr<ICoreWebView2> g_view;
std::wstring g_dir;     // DataDir()
bool g_loaded = false;  // the page has loaded: no navigation after that
Saved g_saved{};
const Words* g_words = &kEnglish;  // the UI language's: WordsFor(g_saved.lang)

bool g_admin = false;       // running as administrator (elevated)
HANDLE g_token = nullptr;   // an impersonation copy of this process's token, for AccessCheck
bool g_listing = false;     // the list thread is running
bool g_listAgain = false;   // something changed while it ran: its list is already old
std::wstring g_lastList;    // the last list sent, for a page that loads again

// The UI language Windows asks for: the top of the user's preferred languages (Settings › Time &
// language › Language & region), not the display language, which can be English with Chinese
// preferred. Traditional Chinese for zh-Hant, zh-TW, zh-HK and zh-MO; English for anything else.
const Words& WindowsWords() {
  constexpr wchar_t kKey[] = L"Control Panel\\International\\User Profile";
  std::wstring top;
  DWORD size = 0;
  if (RegGetValueW(HKEY_CURRENT_USER, kKey, L"Languages", RRF_RT_REG_MULTI_SZ, nullptr, nullptr, &size) == ERROR_SUCCESS &&
      size) {
    std::wstring list(size / sizeof(wchar_t) + 1, L'\0');
    if (RegGetValueW(HKEY_CURRENT_USER, kKey, L"Languages", RRF_RT_REG_MULTI_SZ, nullptr, list.data(), &size) ==
        ERROR_SUCCESS)
      top = list.c_str();  // the first of the list
  }
  if (top.empty()) {  // no list: the display language
    wchar_t name[LOCALE_NAME_MAX_LENGTH];
    if (LCIDToLocaleName(MAKELCID(GetUserDefaultUILanguage(), SORT_DEFAULT), name, LOCALE_NAME_MAX_LENGTH, 0)) top = name;
  }
  const auto has = [&](const wchar_t* part) { return top.find(part) != std::wstring::npos; };
  const bool zh = top.rfind(L"zh", 0) == 0 && (top.size() == 2 || top[2] == L'-');
  return zh && !has(L"Hans") && (has(L"Hant") || has(L"-TW") || has(L"-HK") || has(L"-MO")) ? kChinese : kEnglish;
}

// The words for the page's language setting: "en", "zh-TW", or "auto" (or none yet) for Windows' choice.
const Words& WordsFor(const std::wstring& setting) {
  if (setting == kEnglish.lang) return kEnglish;
  if (setting == kChinese.lang) return kChinese;
  return WindowsWords();
}

// `pattern` with {1}, {2}... replaced by `args`.
std::wstring Fill(const wchar_t* pattern, std::initializer_list<std::wstring> args) {
  std::wstring s = pattern;
  int i = 0;
  for (const auto& a : args) {
    const std::wstring mark = L"{" + core::Num(++i) + L"}";
    if (const size_t at = s.find(mark); at != std::wstring::npos) s.replace(at, mark.size(), a);
  }
  return s;
}

void Fatal(const wchar_t* msg) { MessageBoxW(g_hwnd, msg, g_words->appName, MB_ICONERROR); }

int Scale(int css, UINT dpi) { return MulDiv(css, dpi, 96); }

std::wstring Wide(const std::string& s) {
  if (s.empty()) return {};
  std::wstring w(MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0), L'\0');
  MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), w.data(), (int)w.size());
  return w;
}

std::string Utf8(const std::wstring& w) {
  if (w.empty()) return {};
  std::string s(WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), nullptr, 0, nullptr, nullptr), '\0');
  WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), s.data(), (int)s.size(), nullptr, nullptr);
  return s;
}

void Post(const std::wstring& json) {
  if (g_view) g_view->PostWebMessageAsJson(json.c_str());
}

// `s` cut at its first n - 1 line breaks: always n parts, empty where `s` ran out.
std::vector<std::wstring> Split(const std::wstring& s, size_t n) {
  std::vector<std::wstring> parts;
  size_t at = 0;
  while (parts.size() + 1 < n) {
    const size_t nl = s.find(L'\n', at);
    if (nl == std::wstring::npos) break;
    parts.push_back(s.substr(at, nl - at));
    at = nl + 1;
  }
  parts.push_back(at <= s.size() ? s.substr(at) : L"");
  parts.resize(n);
  return parts;
}

// Windows' own words for an error code (a Win32 error or an HRESULT): in the UI language if Windows
// has that language, else in its own.
std::wstring ErrorText(DWORD err) {
  wchar_t* buf = nullptr;
  for (const DWORD lang : {(DWORD)g_words->langId, 0ul}) {
    if (FormatMessageW(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS,
                       nullptr, err, lang, (LPWSTR)&buf, 0, nullptr))
      break;
  }
  std::wstring s = buf ? buf : Fill(g_words->error, {err > 0xFFFF ? L"0x" + core::Hex(err, 8) : core::Num(err)});
  LocalFree(buf);
  while (!s.empty() && (s.back() == L'\n' || s.back() == L'\r' || s.back() == L' ')) s.pop_back();
  return s;
}

// A Win32 error for an HRESULT: its code if it carries one (E_ACCESSDENIED -> 5), else itself.
DWORD FromHr(HRESULT hr) { return HRESULT_FACILITY(hr) == FACILITY_WIN32 ? HRESULT_CODE(hr) : (DWORD)hr; }

std::wstring KnownFolder(REFKNOWNFOLDERID id) {
  PWSTR p = nullptr;
  std::wstring dir;
  if (SUCCEEDED(SHGetKnownFolderPath(id, KF_FLAG_DONT_VERIFY, nullptr, &p))) dir = p;
  CoTaskMemFree(p);
  return dir;
}

// ---------- our own data: %LOCALAPPDATA%\StartupManager ----------

// Where WebView2 keeps its cache and the page its settings: away from the exe, so the exe can sit
// anywhere on its own. Empty if Windows can't say (then nothing is remembered).
std::wstring DataDir() {
  const std::wstring base = KnownFolder(FOLDERID_LocalAppData);
  return base.empty() ? base : base + L"\\StartupManager";
}

// The whole file, or empty if it can't be read.
std::string ReadAll(const std::wstring& path) {
  HANDLE f = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
  if (f == INVALID_HANDLE_VALUE) return {};
  std::string s;
  LARGE_INTEGER size;
  if (GetFileSizeEx(f, &size) && size.QuadPart < (1 << 20)) {
    s.resize((size_t)size.QuadPart);
    DWORD got = 0;
    if (!ReadFile(f, s.data(), (DWORD)s.size(), &got, nullptr) || got != s.size()) s.clear();
  }
  CloseHandle(f);
  return s;
}

// Writes through a temporary file, so the old file stays whole if this fails halfway.
bool WriteAll(const std::wstring& path, const std::string& data) {
  const std::wstring tmp = path + L".tmp";
  HANDLE f = CreateFileW(tmp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr);
  if (f == INVALID_HANDLE_VALUE) return false;
  DWORD put = 0;
  const bool ok = WriteFile(f, data.data(), (DWORD)data.size(), &put, nullptr) && put == data.size();
  CloseHandle(f);
  if (ok && MoveFileExW(tmp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING)) return true;
  DeleteFileW(tmp.c_str());
  return false;
}

void SaveData(const std::wstring& name, const std::string& data) {
  if (g_dir.empty()) return;
  CreateDirectoryW(g_dir.c_str(), nullptr);
  WriteAll(g_dir + L"\\" + name, data);
}

void SaveWindow() {
  g_saved.place.length = sizeof g_saved.place;
  if (GetWindowPlacement(g_hwnd, &g_saved.place))
    SaveData(L"window.bin", std::string(reinterpret_cast<const char*>(&g_saved), sizeof g_saved));
}

// ---------- reading what is there ----------

// A BSTR that frees itself.
class Bstr {
 public:
  Bstr() = default;
  explicit Bstr(const std::wstring& s) : b_(SysAllocStringLen(s.data(), (UINT)s.size())) {}
  Bstr(const Bstr&) = delete;
  Bstr& operator=(const Bstr&) = delete;
  ~Bstr() { SysFreeString(b_); }
  BSTR* Out() {
    SysFreeString(b_);
    b_ = nullptr;
    return &b_;
  }
  BSTR get() const { return b_; }
  std::wstring str() const { return b_ ? std::wstring(b_, SysStringLen(b_)) : std::wstring(); }

 private:
  BSTR b_ = nullptr;
};

VARIANT Index(LONG i) {
  VARIANT v;
  VariantInit(&v);
  v.vt = VT_I4;
  v.lVal = i;
  return v;
}

HKEY Root(const core::SrcInfo& s) { return s.machine ? HKEY_LOCAL_MACHINE : HKEY_CURRENT_USER; }

std::wstring StartupFolder(const core::SrcInfo& s) {
  return KnownFolder(s.src == core::Src::FolderCommon ? FOLDERID_CommonStartup : FOLDERID_Startup);
}

std::wstring Expand(const std::wstring& s) {
  if (s.find(L'%') == std::wstring::npos) return s;
  const DWORD n = ExpandEnvironmentStringsW(s.c_str(), nullptr, 0);
  if (!n) return s;
  std::wstring out(n, L'\0');
  const DWORD got = ExpandEnvironmentStringsW(s.c_str(), out.data(), n);
  if (!got || got > n) return s;
  out.resize(got - 1);
  return out;
}

// The file at `path` (a full path), or empty if there is none. A 32-bit program's System32 is
// really SysWOW64, so for an item in the 32-bit Run key that folder is looked in too.
std::wstring RealFile(const std::wstring& path, bool wow32) {
  if (!core::IsAbsolute(path)) return {};
  const DWORD a = GetFileAttributesW(path.c_str());
  if (a != INVALID_FILE_ATTRIBUTES) return a & FILE_ATTRIBUTE_DIRECTORY ? L"" : path;
  wchar_t sys[MAX_PATH], wow[MAX_PATH];
  const UINT n = wow32 ? GetSystemDirectoryW(sys, MAX_PATH) : 0;
  if (!n || n >= MAX_PATH || !GetSystemWow64DirectoryW(wow, MAX_PATH)) return {};
  if (path.size() <= n || path[n] != L'\\' || core::Lower(path.substr(0, n)) != core::Lower(sys)) return {};
  return RealFile(wow + path.substr(n), false);
}

// A program named without a folder, found the way Windows would: the system folders, then PATH.
std::wstring Search(const std::wstring& name) {
  wchar_t buf[MAX_PATH * 2];
  const DWORD n = SearchPathW(nullptr, name.c_str(), L".exe", (DWORD)std::size(buf), buf, nullptr);
  return n && n < std::size(buf) ? std::wstring(buf, n) : L"";
}

// A task's description can point into a DLL ("$(@%SystemRoot%\system32\x.dll,-101)"): its text.
std::wstring Indirect(std::wstring s) {
  if (s.starts_with(L"$(@") && s.ends_with(L")")) s = s.substr(2, s.size() - 3);
  if (!s.starts_with(L"@")) return s;
  wchar_t buf[2048];
  return SUCCEEDED(SHLoadIndirectString(s.c_str(), buf, (UINT)std::size(buf), nullptr)) ? buf : L"";
}

// The StartupApproved value for a Run value or startup-folder file: on or off, and since when.
void ReadApproved(core::Item& it) {
  uint8_t v[64];
  DWORD n = sizeof v;
  if (RegGetValueW(Root(*it.src), it.src->approved, it.name.c_str(), RRF_RT_REG_BINARY, nullptr, v, &n) != ERROR_SUCCESS)
    n = 0;
  it.on = core::ApprovedOn(v, n);
  it.since = core::UnixMs(core::ApprovedSince(v, n));
}

void ReadRun(const core::SrcInfo& s, std::vector<core::Item>& out) {
  HKEY k = nullptr;
  if (RegOpenKeyExW(Root(s), s.key, 0, KEY_READ, &k) != ERROR_SUCCESS) return;
  std::wstring name(16384, L'\0');  // the longest a value name can be
  for (DWORD i = 0;; ++i) {
    DWORD nameLen = (DWORD)name.size(), type = 0, size = 0;
    const LSTATUS r = RegEnumValueW(k, i, name.data(), &nameLen, nullptr, &type, nullptr, &size);
    if (r == ERROR_NO_MORE_ITEMS) break;
    if (r != ERROR_SUCCESS || !nameLen || (type != REG_SZ && type != REG_EXPAND_SZ)) continue;
    core::Item it;
    it.src = &s;
    it.name.assign(name.data(), nameLen);
    std::wstring value(size / sizeof(wchar_t) + 1, L'\0');
    DWORD got = (DWORD)(value.size() * sizeof(wchar_t));
    if (RegQueryValueExW(k, it.name.c_str(), nullptr, nullptr, (BYTE*)value.data(), &got) != ERROR_SUCCESS) continue;
    it.cmd = value.c_str();
    it.title = it.name;
    it.loc = (s.machine ? L"HKEY_LOCAL_MACHINE\\" : L"HKEY_CURRENT_USER\\") + std::wstring(s.key);
    it.lock = s.machine && !g_admin;
    ReadApproved(it);
    out.push_back(std::move(it));
  }
  RegCloseKey(k);
}

// What a shortcut starts: its target, quoted, and its arguments. Empty for one to something that
// isn't a file (a Store app, an installer's advertised shortcut).
std::wstring ShortcutCommand(const std::wstring& lnk) {
  ComPtr<IShellLinkW> link;
  ComPtr<IPersistFile> file;
  if (FAILED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&link))) ||
      FAILED(link.As(&file)) || FAILED(file->Load(lnk.c_str(), STGM_READ)))
    return {};
  wchar_t target[2048] = L"", args[2048] = L"";
  if (link->GetPath(target, (int)std::size(target), nullptr, SLGP_RAWPATH) != S_OK || !target[0]) return {};
  link->GetArguments(args, (int)std::size(args));
  return L"\"" + std::wstring(target) + L"\"" + (args[0] ? L" " + std::wstring(args) : L"");
}

void ReadFolder(const core::SrcInfo& s, std::vector<core::Item>& out) {
  const std::wstring dir = StartupFolder(s);
  if (dir.empty()) return;
  WIN32_FIND_DATAW f;
  HANDLE h = FindFirstFileExW((dir + L"\\*").c_str(), FindExInfoBasic, &f, FindExSearchNameMatch, nullptr, 0);
  if (h == INVALID_HANDLE_VALUE) return;
  do {
    if (f.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY || _wcsicmp(f.cFileName, L"desktop.ini") == 0) continue;
    core::Item it;
    it.src = &s;
    it.name = f.cFileName;
    it.title = core::TitleFor(s, it.name);
    it.shortcut = dir + L"\\" + it.name;
    it.cmd = core::Lower(it.name).ends_with(L".lnk") ? ShortcutCommand(it.shortcut) : L"\"" + it.shortcut + L"\"";
    it.loc = dir;
    it.lock = s.machine && !g_admin;
    ReadApproved(it);
    out.push_back(std::move(it));
  } while (FindNextFileW(h, &f));
  FindClose(h);
}

// Whether this process may change a task: its security descriptor, checked against our token
// (which, not elevated, doesn't count the Administrators group). If that can't be read, only an
// administrator is assumed to.
bool CanChange(IRegisteredTask* t) {
  Bstr sddl;
  PSECURITY_DESCRIPTOR sd = nullptr;
  if (!g_token ||
      FAILED(t->GetSecurityDescriptor(OWNER_SECURITY_INFORMATION | GROUP_SECURITY_INFORMATION | DACL_SECURITY_INFORMATION,
                                      sddl.Out())) ||
      !sddl.get() || !ConvertStringSecurityDescriptorToSecurityDescriptorW(sddl.get(), SDDL_REVISION_1, &sd, nullptr))
    return g_admin;
  GENERIC_MAPPING map{FILE_GENERIC_READ, FILE_GENERIC_WRITE, FILE_GENERIC_EXECUTE, FILE_ALL_ACCESS};
  PRIVILEGE_SET privileges{};
  DWORD size = sizeof privileges, granted = 0;
  BOOL allowed = FALSE;
  const BOOL checked = AccessCheck(sd, g_token, FILE_WRITE_DATA, &map, &privileges, &size, &granted, &allowed);
  LocalFree(sd);
  return checked ? allowed != FALSE : g_admin;
}

// A task that starts at sign-in or at boot, with the program it runs; others are left out.
void ReadTask(IRegisteredTask* t, std::vector<core::Item>& out) {
  ComPtr<ITaskDefinition> def;
  ComPtr<ITriggerCollection> triggers;
  LONG n = 0;
  if (FAILED(t->get_Definition(&def)) || FAILED(def->get_Triggers(&triggers)) || FAILED(triggers->get_Count(&n))) return;
  core::Item it;
  for (LONG i = 1; i <= n && it.trigger.empty(); ++i) {
    ComPtr<ITrigger> tr;
    TASK_TRIGGER_TYPE2 type{};
    if (FAILED(triggers->get_Item(i, &tr)) || FAILED(tr->get_Type(&type))) continue;
    if (type == TASK_TRIGGER_BOOT) it.trigger = L"boot";
    if (type == TASK_TRIGGER_LOGON) {
      it.trigger = L"logon";
      ComPtr<ILogonTrigger> logon;
      Bstr user;
      if (SUCCEEDED(tr.As(&logon)) && SUCCEEDED(logon->get_UserId(user.Out()))) it.user = user.str();
    }
  }
  Bstr path;
  if (it.trigger.empty() || FAILED(t->get_Path(path.Out())) || !path.get()) return;
  VARIANT_BOOL on = VARIANT_TRUE;
  t->get_Enabled(&on);
  it.src = &core::Info(core::Src::Task);
  it.name = path.str();
  it.title = core::TitleFor(*it.src, it.name);
  it.loc = core::TaskFolder(it.name);
  it.on = on != VARIANT_FALSE;
  it.windows = core::IsWindowsTask(it.name);
  it.lock = !CanChange(t);
  ComPtr<IRegistrationInfo> reg;
  Bstr about;
  if (SUCCEEDED(def->get_RegistrationInfo(&reg)) && SUCCEEDED(reg->get_Description(about.Out())))
    it.about = Indirect(about.str());
  ComPtr<IActionCollection> actions;
  LONG na = 0;
  if (SUCCEEDED(def->get_Actions(&actions))) actions->get_Count(&na);
  for (LONG i = 1; i <= na && it.cmd.empty(); ++i) {  // the first action that is a program or a COM handler
    ComPtr<IAction> a;
    TASK_ACTION_TYPE type{};
    if (FAILED(actions->get_Item(i, &a)) || FAILED(a->get_Type(&type))) continue;
    ComPtr<IExecAction> exec;
    ComPtr<IComHandlerAction> com;
    if (type == TASK_ACTION_EXEC && SUCCEEDED(a.As(&exec))) {
      Bstr program, args;
      exec->get_Path(program.Out());
      exec->get_Arguments(args.Out());
      std::wstring p = program.str();
      if (!p.empty() && p[0] != L'"') p = L"\"" + p + L"\"";
      it.cmd = p + (args.str().empty() || p.empty() ? L"" : L" ") + args.str();
    } else if (type == TASK_ACTION_COM_HANDLER && SUCCEEDED(a.As(&com))) {
      Bstr id;
      com->get_ClassId(id.Out());
      it.cmd = id.str();
      it.com = true;
    }
  }
  out.push_back(std::move(it));
}

void ReadTaskFolder(ITaskFolder* folder, std::vector<core::Item>& out) {
  ComPtr<IRegisteredTaskCollection> tasks;
  LONG n = 0;
  if (SUCCEEDED(folder->GetTasks(TASK_ENUM_HIDDEN, &tasks)) && SUCCEEDED(tasks->get_Count(&n)))
    for (LONG i = 1; i <= n; ++i) {
      ComPtr<IRegisteredTask> t;
      if (SUCCEEDED(tasks->get_Item(Index(i), &t))) ReadTask(t.Get(), out);
    }
  ComPtr<ITaskFolderCollection> subs;
  n = 0;
  if (SUCCEEDED(folder->GetFolders(0, &subs)) && SUCCEEDED(subs->get_Count(&n)))
    for (LONG i = 1; i <= n; ++i) {
      ComPtr<ITaskFolder> sub;
      if (SUCCEEDED(subs->get_Item(Index(i), &sub))) ReadTaskFolder(sub.Get(), out);
    }
}

ComPtr<ITaskService> TaskService() {
  ComPtr<ITaskService> svc;
  VARIANT none;
  VariantInit(&none);
  if (FAILED(CoCreateInstance(__uuidof(TaskScheduler), nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&svc))) ||
      FAILED(svc->Connect(none, none, none, none)))
    svc.Reset();
  return svc;
}

ComPtr<ITaskFolder> TaskFolder(ITaskService* svc, const std::wstring& path) {
  ComPtr<ITaskFolder> folder;
  if (svc) svc->GetFolder(Bstr(path).get(), &folder);
  return folder;
}

// Sets `file` (and `missing`) to the program the item's command runs: for rundll32, the DLL it loads.
void Locate(core::Item& it) {
  if (it.com || it.cmd.empty()) return;
  const bool wow = it.src->src == core::Src::RunMachine32;
  const core::Command c = core::SplitCommand(Expand(it.cmd), [wow](const std::wstring& p) { return !RealFile(p, wow).empty(); });
  std::wstring file = c.exe;
  if (core::IsRundll32(file))
    if (std::wstring dll = core::Rundll32Dll(c.args); !dll.empty()) file = std::move(dll);
  if (file.empty() || file.find(L':') != std::wstring::npos && !core::IsAbsolute(file)) return;  // a URL
  if (!core::IsAbsolute(file)) {
    it.file = Search(file);  // not found: can't say where it is, nor that it's gone
    return;
  }
  const std::wstring real = RealFile(file, wow);
  it.file = real.empty() ? file : real;
  it.missing = real.empty();
}

// CompanyName and FileDescription from a program's version information, in Windows' language
// where the file has it.
void VersionStrings(const std::wstring& file, std::wstring& company, std::wstring& desc) {
  DWORD ignored = 0;
  const DWORD n = GetFileVersionInfoSizeExW(FILE_VER_GET_LOCALISED, file.c_str(), &ignored);
  if (!n) return;
  std::vector<uint8_t> buf(n);
  if (!GetFileVersionInfoExW(FILE_VER_GET_LOCALISED, file.c_str(), 0, n, buf.data())) return;
  struct LangCp {
    WORD lang, cp;
  }* tr = nullptr;
  UINT len = 0;
  std::vector<std::wstring> blocks;
  if (VerQueryValueW(buf.data(), L"\\VarFileInfo\\Translation", (void**)&tr, &len) && tr && len >= sizeof(LangCp))
    blocks.push_back(core::Hex(tr->lang, 4) + core::Hex(tr->cp, 4));
  blocks.push_back(L"040904B0");
  blocks.push_back(L"040904E4");
  const auto get = [&](const wchar_t* key) {
    for (const auto& b : blocks) {
      wchar_t* v = nullptr;
      UINT l = 0;
      if (VerQueryValueW(buf.data(), (L"\\StringFileInfo\\" + b + L"\\" + key).c_str(), (void**)&v, &l) && v && l > 1)
        return std::wstring(core::Trim(std::wstring_view(v, wcsnlen(v, l))));
    }
    return std::wstring();
  };
  company = get(L"CompanyName");
  desc = get(L"FileDescription");
}

// The icon Explorer shows for `path`, 48 px, as a PNG data URL; empty if there is none.
std::wstring IconUrl(const std::wstring& path) {
  SHFILEINFOW sfi{};
  ComPtr<IImageList> list;
  HICON icon = nullptr;
  if (!SHGetFileInfoW(path.c_str(), 0, &sfi, sizeof sfi, SHGFI_SYSICONINDEX) ||
      FAILED(SHGetImageList(SHIL_EXTRALARGE, IID_PPV_ARGS(&list))) || FAILED(list->GetIcon(sfi.iIcon, ILD_TRANSPARENT, &icon)) ||
      !icon)
    return {};
  std::wstring url;
  ComPtr<IWICImagingFactory> wic;
  ComPtr<IWICBitmap> bmp;
  ComPtr<IStream> stream;
  ComPtr<IWICBitmapEncoder> enc;
  ComPtr<IWICBitmapFrameEncode> frame;
  HGLOBAL mem = nullptr;
  STATSTG st{};
  if (SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wic))) &&
      SUCCEEDED(wic->CreateBitmapFromHICON(icon, &bmp)) && SUCCEEDED(CreateStreamOnHGlobal(nullptr, TRUE, &stream)) &&
      SUCCEEDED(wic->CreateEncoder(GUID_ContainerFormatPng, nullptr, &enc)) &&
      SUCCEEDED(enc->Initialize(stream.Get(), WICBitmapEncoderNoCache)) && SUCCEEDED(enc->CreateNewFrame(&frame, nullptr)) &&
      SUCCEEDED(frame->Initialize(nullptr)) && SUCCEEDED(frame->WriteSource(bmp.Get(), nullptr)) &&
      SUCCEEDED(frame->Commit()) && SUCCEEDED(enc->Commit()) && SUCCEEDED(GetHGlobalFromStream(stream.Get(), &mem)) &&
      SUCCEEDED(stream->Stat(&st, STATFLAG_NONAME))) {
    if (const auto* p = static_cast<const uint8_t*>(GlobalLock(mem))) {
      url = L"data:image/png;base64," + core::Base64(p, (size_t)st.cbSize.QuadPart);
      GlobalUnlock(mem);
    }
  }
  DestroyIcon(icon);
  return url;
}

// What Windows says about a file, read once: icons and version information are slow to get.
// The list thread's alone (one runs at a time); kept from one list to the next.
struct FileFacts {
  bool versionRead = false, iconRead = false;
  std::wstring pub, desc, icon;
};
std::map<std::wstring, FileFacts> g_facts;  // by lower-case path

// Fills in the program's publisher and description, and the item's icon: a shortcut's own (which
// is what Explorer shows), else its program's.
void Describe(core::Item& it, std::vector<std::wstring>& icons, std::map<std::wstring, int>& iconAt) {
  if (!it.file.empty() && !it.missing) {
    FileFacts& f = g_facts[core::Lower(it.file)];
    if (!f.versionRead) VersionStrings(it.file, f.pub, f.desc);
    f.versionRead = true;
    it.pub = f.pub;
    it.desc = f.desc;
  }
  const std::wstring from = !it.shortcut.empty() ? it.shortcut : it.missing ? L"" : it.file;
  if (from.empty()) return;
  const std::wstring key = core::Lower(from);
  if (const auto at = iconAt.find(key); at != iconAt.end()) {
    it.icon = at->second;
    return;
  }
  FileFacts& f = g_facts[key];
  if (!f.iconRead) f.icon = IconUrl(from);
  f.iconRead = true;
  if (f.icon.empty()) return;
  it.icon = (int)icons.size();
  iconAt[key] = it.icon;
  icons.push_back(f.icon);
}

// Everything that starts with Windows, as one "items" message for the UI thread to pass on.
DWORD WINAPI ListThread(void*) {
  const HRESULT co = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
  std::vector<core::Item> items;
  for (const core::Src s : {core::Src::RunUser, core::Src::RunMachine, core::Src::RunMachine32}) ReadRun(core::Info(s), items);
  for (const core::Src s : {core::Src::FolderUser, core::Src::FolderCommon}) ReadFolder(core::Info(s), items);
  if (const ComPtr<ITaskService> svc = TaskService())
    if (const ComPtr<ITaskFolder> root = TaskFolder(svc.Get(), L"\\")) ReadTaskFolder(root.Get(), items);
  std::vector<std::wstring> icons;
  std::map<std::wstring, int> iconAt;
  for (core::Item& it : items) {
    Locate(it);
    Describe(it, icons, iconAt);
  }
  auto json = std::make_unique<std::wstring>(core::ListJson(items, icons, g_admin));
  if (SUCCEEDED(co)) CoUninitialize();
  if (PostMessageW(g_hwnd, kListMsg, 0, (LPARAM)json.get())) json.release();
  return 0;
}

// Reads the list again; if it is being read, again once that's done (that one is already old).
void StartList() {
  if (g_listing) {
    g_listAgain = true;
    return;
  }
  g_listing = true;
  if (HANDLE t = CreateThread(nullptr, 0, ListThread, nullptr, 0, nullptr)) CloseHandle(t);
  else g_listing = false;
}

void OnList(std::unique_ptr<std::wstring> json) {
  g_listing = false;
  if (g_listAgain) {
    g_listAgain = false;
    StartList();
    return;
  }
  g_lastList = std::move(*json);
  Post(g_lastList);
}

// ---------- changing items ----------

uint64_t NowFileTime() {
  FILETIME ft;
  GetSystemTimeAsFileTime(&ft);
  return (uint64_t)ft.dwHighDateTime << 32 | ft.dwLowDateTime;
}

// Whether a Run value or startup-folder file is still there: turning it off mustn't leave a value
// for nothing.
bool Exists(const core::SrcInfo& s, const std::wstring& name) {
  if (core::IsRun(s)) return RegGetValueW(Root(s), s.key, name.c_str(), RRF_RT_ANY, nullptr, nullptr, nullptr) == ERROR_SUCCESS;
  return GetFileAttributesW((StartupFolder(s) + L"\\" + name).c_str()) != INVALID_FILE_ATTRIBUTES;
}

// Turns an item on or off: a task's own setting; for the rest, the StartupApproved value Task
// Manager uses. 0 or the error.
DWORD SetOn(const core::SrcInfo& s, const std::wstring& name, bool on) {
  if (s.src == core::Src::Task) {
    const ComPtr<ITaskService> svc = TaskService();
    const ComPtr<ITaskFolder> root = TaskFolder(svc.Get(), L"\\");
    ComPtr<IRegisteredTask> task;
    HRESULT hr = root ? root->GetTask(Bstr(name).get(), &task) : E_FAIL;
    if (SUCCEEDED(hr)) hr = task->put_Enabled(on ? VARIANT_TRUE : VARIANT_FALSE);
    return FAILED(hr) ? FromHr(hr) : 0;
  }
  if (!Exists(s, name)) return ERROR_FILE_NOT_FOUND;
  HKEY k = nullptr;
  LSTATUS r = RegCreateKeyExW(Root(s), s.approved, 0, nullptr, 0, KEY_SET_VALUE, nullptr, &k, nullptr);
  if (r == ERROR_SUCCESS) {
    const auto v = core::ApprovedValue(on, NowFileTime());
    r = RegSetValueExW(k, name.c_str(), 0, REG_BINARY, v.data(), (DWORD)v.size());
    RegCloseKey(k);
  }
  return r;
}

// Deletes an item for good: the Run value, the file in the startup folder (and either one's
// StartupApproved value), or the task. 0 or the error.
DWORD Remove(const core::SrcInfo& s, const std::wstring& name) {
  if (s.src == core::Src::Task) {
    const ComPtr<ITaskService> svc = TaskService();
    const ComPtr<ITaskFolder> folder = TaskFolder(svc.Get(), core::TaskFolder(name));
    const HRESULT hr = folder ? folder->DeleteTask(Bstr(core::TaskName(name)).get(), 0) : E_FAIL;
    return FAILED(hr) ? FromHr(hr) : 0;
  }
  DWORD err = 0;
  if (core::IsRun(s)) {
    const LSTATUS r = RegDeleteKeyValueW(Root(s), s.key, name.c_str());
    if (r != ERROR_SUCCESS && r != ERROR_FILE_NOT_FOUND) err = r;
  } else if (!DeleteFileW((StartupFolder(s) + L"\\" + name).c_str())) {
    err = GetLastError();
    if (err == ERROR_FILE_NOT_FOUND) err = 0;
  }
  if (!err) RegDeleteKeyValueW(Root(s), s.approved, name.c_str());
  return err;
}

// "set\n<id>\n<1|0>" or "delete\n<id>": the page hears "done" or "failed", then gets the list again.
void Change(const std::wstring& verb, const std::wstring& rest) {
  const auto f = Split(rest, 2);
  std::wstring name;
  const core::SrcInfo* s = core::ParseId(f[0], name);
  const bool del = verb == L"delete", on = f[1] == L"1";
  const DWORD err = !s ? ERROR_INVALID_PARAMETER : del ? Remove(*s, name) : SetOn(*s, name, on);
  const std::wstring op = del ? L"delete" : on ? L"on" : L"off";
  if (err)
    Post(L"{\"type\":\"failed\",\"id\":" + Json(f[0]) + L",\"op\":\"" + op + L"\",\"error\":" + Json(ErrorText(err)) +
         L",\"denied\":" + core::Bool(err == ERROR_ACCESS_DENIED) + L"}");
  else
    Post(L"{\"type\":\"done\",\"id\":" + Json(f[0]) + L",\"op\":\"" + op + L"\"}");
  StartList();
}

// ---------- the rest the page asks for ----------

void SetClipboard(const std::wstring& text) {
  if (!OpenClipboard(g_hwnd)) return;
  EmptyClipboard();
  const size_t bytes = (text.size() + 1) * sizeof(wchar_t);
  if (HGLOBAL mem = GlobalAlloc(GMEM_MOVEABLE, bytes)) {
    memcpy(GlobalLock(mem), text.c_str(), bytes);
    GlobalUnlock(mem);
    if (!SetClipboardData(CF_UNICODETEXT, mem)) GlobalFree(mem);
  }
  CloseClipboard();
}

// A folder opens in Explorer; a file's folder opens with it selected.
void OpenInExplorer(const std::wstring& path) {
  const DWORD a = GetFileAttributesW(path.c_str());
  if (a == INVALID_FILE_ATTRIBUTES) return;
  if (a & FILE_ATTRIBUTE_DIRECTORY) {
    ShellExecuteW(g_hwnd, L"open", path.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
  } else if (PIDLIST_ABSOLUTE pidl = ILCreateFromPathW(path.c_str())) {
    SHOpenFolderAndSelectItems(pidl, 0, nullptr, 0);
    ILFree(pidl);
  }
}

bool IsElevated() {
  HANDLE token = nullptr;
  TOKEN_ELEVATION e{};
  DWORD got = 0;
  const bool yes = OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token) &&
                   GetTokenInformation(token, TokenElevation, &e, sizeof e, &got) && e.TokenIsElevated;
  if (token) CloseHandle(token);
  return yes;
}

// The same exe as administrator; this window closes if it starts.
void Elevate() {
  wchar_t exe[MAX_PATH];
  if (!GetModuleFileNameW(nullptr, exe, MAX_PATH)) return;
  SaveWindow();  // the new one opens where this one is
  SHELLEXECUTEINFOW sei{sizeof sei};
  sei.lpVerb = L"runas";
  sei.lpFile = exe;
  sei.hwnd = g_hwnd;
  sei.nShow = SW_SHOWNORMAL;
  if (ShellExecuteExW(&sei)) DestroyWindow(g_hwnd);
}

// The title bar and the window behind the page take the page's theme and its --chrome color.
void ApplyTheme(BOOL dark, COLORREF chrome) {
  g_saved.dark = dark;
  g_saved.chrome = chrome;
  DwmSetWindowAttribute(g_hwnd, 20 /* DWMWA_USE_IMMERSIVE_DARK_MODE */, &dark, sizeof dark);
  DwmSetWindowAttribute(g_hwnd, 35 /* DWMWA_CAPTION_COLOR, Windows 11 */, &chrome, sizeof chrome);
  HBRUSH old = g_brush;
  g_brush = CreateSolidBrush(chrome);
  SetClassLongPtrW(g_hwnd, GCLP_HBRBACKGROUND, (LONG_PTR)g_brush);
  if (old) DeleteObject(old);
  ComPtr<ICoreWebView2Controller2> c2;
  if (g_ctl && SUCCEEDED(g_ctl.As(&c2)))
    c2->put_DefaultBackgroundColor({255, GetRValue(chrome), GetGValue(chrome), GetBValue(chrome)});
}

// "init": the version, Windows' language, the saved settings, and whether this runs as administrator.
void SendInit() {
  Post(L"{\"type\":\"init\",\"version\":\"" APP_VERSION L"\",\"winLang\":" + Json(WindowsWords().lang) + L",\"state\":" +
       Json(g_dir.empty() ? L"" : Wide(ReadAll(g_dir + L"\\settings.json"))) + L",\"admin\":" + core::Bool(g_admin) + L"}");
}

// One message from the page: a verb on the first line, then its fields, one per line.
void Handle(const std::wstring& m) {
  const size_t nl = m.find(L'\n');
  const std::wstring verb = m.substr(0, nl);
  const std::wstring rest = nl == std::wstring::npos ? L"" : m.substr(nl + 1);
  if (verb == L"ready") {
    SendInit();
    if (!g_lastList.empty()) Post(g_lastList);
    StartList();
  } else if (verb == L"state") {
    SaveData(L"settings.json", Utf8(rest));
  } else if (verb == L"list") {
    StartList();
  } else if (verb == L"set" || verb == L"delete") {
    Change(verb, rest);
  } else if (verb == L"open") {  // open\n<path>
    OpenInExplorer(rest);
  } else if (verb == L"properties") {  // properties\n<path>
    if (GetFileAttributesW(rest.c_str()) != INVALID_FILE_ATTRIBUTES)
      SHObjectProperties(g_hwnd, SHOP_FILEPATH, rest.c_str(), nullptr);
  } else if (verb == L"copy") {  // copy\n<text>
    SetClipboard(rest);
  } else if (verb == L"elevate") {
    Elevate();
  } else if (verb == L"title") {
    SetWindowTextW(g_hwnd, rest.c_str());
  } else if (verb == L"lang") {  // lang\n<auto|en|zh-TW>: the page's setting, kept for the next start too
    wcsncpy_s(g_saved.lang, rest.c_str(), _TRUNCATE);
    g_words = &WordsFor(g_saved.lang);
  } else if (verb == L"theme") {  // theme\n<dark|light>\n#rrggbb
    const auto f = Split(rest, 2);
    if (f[1].size() == 7 && f[1][0] == L'#') {
      const unsigned long c = wcstoul(f[1].c_str() + 1, nullptr, 16);
      ApplyTheme(f[0] == L"dark", RGB(c >> 16 & 0xFF, c >> 8 & 0xFF, c & 0xFF));
    }
  }
}

// ---------- the view ----------

HRESULT OnPageMessage(ICoreWebView2*, ICoreWebView2WebMessageReceivedEventArgs* e) {
  LPWSTR raw = nullptr;
  if (FAILED(e->TryGetWebMessageAsString(&raw)) || !raw) return S_OK;
  auto m = std::make_unique<std::wstring>(raw);
  CoTaskMemFree(raw);
  if (PostMessageW(g_hwnd, kRequestMsg, 0, (LPARAM)m.get())) m.release();
  return S_OK;
}

// Only text fields get the browser's menu (cut, copy, paste); the page has its own elsewhere.
HRESULT OnContextMenu(ICoreWebView2*, ICoreWebView2ContextMenuRequestedEventArgs* e) {
  ComPtr<ICoreWebView2ContextMenuTarget> target;
  BOOL editable = FALSE;
  if (SUCCEEDED(e->get_ContextMenuTarget(&target))) target->get_IsEditable(&editable);
  if (!editable) e->put_Handled(TRUE);
  return S_OK;
}

std::wstring LoadUi() {
  HRSRC res = FindResourceW(nullptr, MAKEINTRESOURCEW(kUiResource), RT_RCDATA);
  HGLOBAL mem = res ? LoadResource(nullptr, res) : nullptr;
  const char* p = mem ? static_cast<const char*>(LockResource(mem)) : nullptr;
  if (!p) return {};
  std::string page(p, SizeofResource(nullptr, res));
  if (page.starts_with("\xEF\xBB\xBF")) page.erase(0, 3);
  return Wide(page);
}

void Navigate() {
  g_loaded = false;
  g_view->NavigateToString(LoadUi().c_str());
}

HRESULT OnController(HRESULT hr, ICoreWebView2Controller* raw) {
  if (SUCCEEDED(hr) && raw) {
    g_ctl = raw;
    g_ctl->get_CoreWebView2(&g_view);
  }
  if (!g_view) {
    Fatal(g_words->noWebView);
    PostQuitMessage(1);
    return S_OK;
  }
  ApplyTheme(g_saved.dark, g_saved.chrome);
  ComPtr<ICoreWebView2Controller4> c4;
  if (SUCCEEDED(g_ctl.As(&c4))) c4->put_AllowExternalDrop(FALSE);  // a dropped file would replace the page

  ComPtr<ICoreWebView2Settings> s;
  if (SUCCEEDED(g_view->get_Settings(&s))) {
    s->put_AreDevToolsEnabled(FALSE);
    s->put_IsStatusBarEnabled(FALSE);
    s->put_IsZoomControlEnabled(FALSE);
    ComPtr<ICoreWebView2Settings3> s3;  // no browser F5, Ctrl+F...: the page handles its keys
    if (SUCCEEDED(s.As(&s3))) s3->put_AreBrowserAcceleratorKeysEnabled(FALSE);
    ComPtr<ICoreWebView2Settings4> s4;
    if (SUCCEEDED(s.As(&s4))) {
      s4->put_IsGeneralAutofillEnabled(FALSE);
      s4->put_IsPasswordAutosaveEnabled(FALSE);
    }
    ComPtr<ICoreWebView2Settings5> s5;  // a touchpad pinch doesn't zoom the page
    if (SUCCEEDED(s.As(&s5))) s5->put_IsPinchZoomEnabled(FALSE);
    ComPtr<ICoreWebView2Settings6> s6;
    if (SUCCEEDED(s.As(&s6))) s6->put_IsSwipeNavigationEnabled(FALSE);
  }
  EventRegistrationToken token;
  ComPtr<ICoreWebView2_11> v11;
  if (SUCCEEDED(g_view.As(&v11)))
    v11->add_ContextMenuRequested(Callback<ICoreWebView2ContextMenuRequestedEventHandler>(OnContextMenu).Get(), &token);
  g_view->add_WebMessageReceived(Callback<ICoreWebView2WebMessageReceivedEventHandler>(OnPageMessage).Get(), &token);
  // Once the page is up nothing may replace it.
  g_view->add_NavigationStarting(Callback<ICoreWebView2NavigationStartingEventHandler>(
                                     [](ICoreWebView2*, ICoreWebView2NavigationStartingEventArgs* a) {
                                       if (g_loaded) a->put_Cancel(TRUE);
                                       return S_OK;
                                     }).Get(),
                                 &token);
  g_view->add_NavigationCompleted(Callback<ICoreWebView2NavigationCompletedEventHandler>(
                                      [](ICoreWebView2*, ICoreWebView2NavigationCompletedEventArgs*) {
                                        g_loaded = true;
                                        return S_OK;
                                      }).Get(),
                                  &token);
  g_view->add_NewWindowRequested(Callback<ICoreWebView2NewWindowRequestedEventHandler>(
                                     [](ICoreWebView2*, ICoreWebView2NewWindowRequestedEventArgs* a) {
                                       a->put_Handled(TRUE);
                                       return S_OK;
                                     }).Get(),
                                 &token);
  // If the page's process dies, load it again: it gets the last list at once.
  g_view->add_ProcessFailed(Callback<ICoreWebView2ProcessFailedEventHandler>(
                                [](ICoreWebView2*, ICoreWebView2ProcessFailedEventArgs* a) {
                                  COREWEBVIEW2_PROCESS_FAILED_KIND kind;
                                  if (SUCCEEDED(a->get_ProcessFailedKind(&kind)) &&
                                      kind == COREWEBVIEW2_PROCESS_FAILED_KIND_RENDER_PROCESS_EXITED)
                                    Navigate();
                                  return S_OK;
                                }).Get(),
                            &token);

  RECT rc;
  GetClientRect(g_hwnd, &rc);
  g_ctl->put_Bounds(rc);
  Navigate();
  g_ctl->MoveFocus(COREWEBVIEW2_MOVE_FOCUS_REASON_PROGRAMMATIC);
  return S_OK;
}

HRESULT OnEnvironment(HRESULT hr, ICoreWebView2Environment* env) {
  if (SUCCEEDED(hr) && env)
    hr = env->CreateCoreWebView2Controller(
        g_hwnd, Callback<ICoreWebView2CreateCoreWebView2ControllerCompletedHandler>(OnController).Get());
  if (FAILED(hr) || !env) {
    Fatal(g_words->needRuntime);
    PostQuitMessage(1);
  }
  return S_OK;
}

LRESULT CALLBACK WndProc(HWND h, UINT m, WPARAM w, LPARAM l) {
  switch (m) {
    case kRequestMsg: {
      std::unique_ptr<std::wstring> msg(reinterpret_cast<std::wstring*>(l));
      Handle(*msg);
      return 0;
    }
    case kListMsg:
      OnList(std::unique_ptr<std::wstring>(reinterpret_cast<std::wstring*>(l)));
      return 0;
    case WM_SIZE:
      if (g_ctl) {
        RECT rc;
        GetClientRect(h, &rc);
        g_ctl->put_Bounds(rc);
      }
      return 0;
    case WM_MOVE:  // keeps the page's popups by the window
      if (g_ctl) g_ctl->NotifyParentWindowPositionChanged();
      return 0;
    case WM_SETFOCUS:
      if (g_ctl) g_ctl->MoveFocus(COREWEBVIEW2_MOVE_FOCUS_REASON_PROGRAMMATIC);
      return 0;
    case WM_GETMINMAXINFO: {
      const UINT dpi = GetDpiForWindow(h);
      RECT r{0, 0, Scale(kMinW, dpi), Scale(kMinH, dpi)};
      AdjustWindowRectExForDpi(&r, WS_OVERLAPPEDWINDOW, FALSE, 0, dpi);
      reinterpret_cast<MINMAXINFO*>(l)->ptMinTrackSize = {r.right - r.left, r.bottom - r.top};
      return 0;
    }
    case WM_DPICHANGED: {
      const RECT* r = reinterpret_cast<const RECT*>(l);
      SetWindowPos(h, nullptr, r->left, r->top, r->right - r->left, r->bottom - r->top, SWP_NOZORDER | SWP_NOACTIVATE);
      return 0;
    }
    case WM_ENDSESSION:
      if (w) SaveWindow();
      return 0;
    case WM_DESTROY:
      SaveWindow();
      if (g_ctl) g_ctl->Close();
      PostQuitMessage(0);
      return 0;
  }
  return DefWindowProcW(h, m, w, l);
}

bool SystemUsesDark() {
  DWORD light = 1, size = sizeof light;
  RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
               L"AppsUseLightTheme", RRF_RT_REG_DWORD, nullptr, &light, &size);
  return light == 0;
}

}  // namespace

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE, PWSTR, int show) {
  SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
  if (FAILED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED))) return 1;
  g_admin = IsElevated();
  HANDLE token = nullptr;
  if (OpenProcessToken(GetCurrentProcess(), TOKEN_DUPLICATE | TOKEN_QUERY, &token)) {
    if (!DuplicateToken(token, SecurityImpersonation, &g_token)) g_token = nullptr;
    CloseHandle(token);
  }

  g_dir = DataDir();
  const std::string saved = g_dir.empty() ? std::string() : ReadAll(g_dir + L"\\window.bin");
  if (saved.size() == sizeof g_saved) memcpy(&g_saved, saved.data(), saved.size());
  if (g_saved.place.length != sizeof g_saved.place) {
    g_saved = {};
    g_saved.dark = SystemUsesDark();
    g_saved.chrome = g_saved.dark ? kDarkChrome : kLightChrome;
  }
  g_saved.lang[std::size(g_saved.lang) - 1] = 0;
  g_words = &WordsFor(g_saved.lang);
  g_brush = CreateSolidBrush(g_saved.chrome);

  WNDCLASSEXW wc{sizeof wc};
  wc.lpfnWndProc = WndProc;
  wc.hInstance = inst;
  wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
  wc.hIcon = LoadIconW(inst, MAKEINTRESOURCEW(1));  // res/app.rc
  wc.hIconSm = (HICON)LoadImageW(inst, MAKEINTRESOURCEW(1), IMAGE_ICON, GetSystemMetrics(SM_CXSMICON),
                                 GetSystemMetrics(SM_CYSMICON), 0);
  wc.hbrBackground = g_brush;
  wc.lpszClassName = kClass;
  RegisterClassExW(&wc);

  // Centered in the primary monitor's work area, shrunk to fit it.
  const UINT dpi = GetDpiForSystem();
  RECT r{0, 0, Scale(kStartW, dpi), Scale(kStartH, dpi)};
  AdjustWindowRectExForDpi(&r, WS_OVERLAPPEDWINDOW, FALSE, 0, dpi);
  RECT work{0, 0, r.right - r.left, r.bottom - r.top};
  SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0);
  const int w = std::min<int>(r.right - r.left, work.right - work.left);
  const int h = std::min<int>(r.bottom - r.top, work.bottom - work.top);
  g_hwnd = CreateWindowExW(0, kClass, g_words->appName, WS_OVERLAPPEDWINDOW, work.left + (work.right - work.left - w) / 2,
                           work.top + (work.bottom - work.top - h) / 2, w, h, nullptr, nullptr, inst, nullptr);
  if (!g_hwnd) return 1;
  ApplyTheme(g_saved.dark, g_saved.chrome);

  // Back where it was last closed (Windows pulls it onto a screen if that one is gone), and
  // maximized again if it was, unless the shortcut asks for something else.
  if (g_saved.place.length == sizeof g_saved.place) {
    WINDOWPLACEMENT wp = g_saved.place;
    if (wp.showCmd == SW_SHOWMAXIMIZED && (show == SW_SHOWNORMAL || show == SW_SHOWDEFAULT)) show = SW_SHOWMAXIMIZED;
    wp.showCmd = SW_HIDE;
    wp.flags = 0;
    SetWindowPlacement(g_hwnd, &wp);
  }
  ShowWindow(g_hwnd, show);
  UpdateWindow(g_hwnd);

  // Windows 11 style scrollbars that float over the list. Run as administrator, WebView2 gets a
  // folder of its own: one still in use by the copy that just closed (not elevated) would fail.
  auto options = Make<CoreWebView2EnvironmentOptions>();
  ComPtr<ICoreWebView2EnvironmentOptions8> o8;
  if (SUCCEEDED(options.As(&o8))) o8->put_ScrollBarStyle(COREWEBVIEW2_SCROLLBAR_STYLE_FLUENT_OVERLAY);
  const std::wstring webData = g_dir.empty() ? g_dir : g_admin ? g_dir + L"\\Admin" : g_dir;
  HRESULT hr = CreateCoreWebView2EnvironmentWithOptions(
      nullptr, webData.empty() ? nullptr : webData.c_str(), options.Get(),
      Callback<ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler>(OnEnvironment).Get());
  if (FAILED(hr)) {
    Fatal(g_words->needRuntime);
    return 1;
  }

  MSG msg;
  while (GetMessageW(&msg, nullptr, 0, 0)) {
    TranslateMessage(&msg);
    DispatchMessageW(&msg);
  }
  return (int)msg.wParam;
}
