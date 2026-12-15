// Checks src/core.h: text and JSON, item ids, StartupApproved values and command lines.
// Built and run by: powershell -ExecutionPolicy Bypass -File build.ps1 -Test
#include "../src/core.h"

#include <algorithm>
#include <cstdio>
#include <set>

using namespace core;

namespace {

int g_failed = 0, g_passed = 0;

void Check(bool ok, const char* what) {
  if (ok) {
    ++g_passed;
  } else {
    std::printf("FAIL: %s\n", what);
    ++g_failed;
  }
}

// isFile for SplitCommand: only these paths exist.
std::function<bool(const std::wstring&)> Files(std::set<std::wstring> files) {
  return [files = std::move(files)](const std::wstring& p) { return files.count(p) > 0; };
}

bool Is(const Command& c, std::wstring_view exe, std::wstring_view args) { return c.exe == exe && c.args == args; }

void TestText() {
  Check(Num(0) == L"0" && Num(42) == L"42" && Num(18446744073709551615ull) == L"18446744073709551615", "Num");
  Check(Hex(0x0409, 4) == L"0409" && Hex(0x04B0, 4) == L"04B0" && Hex(0xABCDEF, 2) == L"EF", "Hex");
  Check(Json(L"a\"b\\c") == L"\"a\\\"b\\\\c\"", "Json: quotes and backslashes");
  Check(Json(L"x\ny\tz\x01") == L"\"x\\ny\\tz\\u0001\"", "Json: control characters");
  Check(Json(L"中文") == L"\"中文\"", "Json: other text as is");
  const uint8_t foobar[] = {'f', 'o', 'o', 'b', 'a', 'r'};
  Check(Base64(foobar, 0).empty() && Base64(foobar, 1) == L"Zg==" && Base64(foobar, 2) == L"Zm8=" &&
            Base64(foobar, 3) == L"Zm9v" && Base64(foobar, 4) == L"Zm9vYg==" && Base64(foobar, 6) == L"Zm9vYmFy",
        "Base64 (RFC 4648 examples)");
  const uint8_t high[] = {0xFF, 0xFE, 0xFD};
  Check(Base64(high, 3) == L"//79", "Base64: high bytes");
  Check(Lower(L"C:\\Windows\\RunDLL32.EXE") == L"c:\\windows\\rundll32.exe" && Lower(L"ÄB") == L"Äb", "Lower: A-Z only");
  Check(Trim(L"  a b \t") == L"a b" && Trim(L"   ").empty(), "Trim");
  Check(FileName(L"C:\\x\\y.exe") == L"y.exe" && FileName(L"y.exe") == L"y.exe" && FileName(L"C:/x/z") == L"z", "FileName");
  Check(IsAbsolute(L"C:\\x") && IsAbsolute(L"d:/x") && IsAbsolute(L"\\\\server\\share\\x") && !IsAbsolute(L"x.exe") &&
            !IsAbsolute(L"C:x") && !IsAbsolute(L"\\x"),
        "IsAbsolute");
}

void TestSources() {
  for (int i = 0; i < int(std::size(kSources)); ++i) Check(int(kSources[i].src) == i, "kSources is in Src order");
  Check(IsRun(Info(Src::RunUser)) && IsRun(Info(Src::RunMachine32)) && !IsRun(Info(Src::FolderUser)) && !IsRun(Info(Src::Task)),
        "IsRun");
  Check(IsFolder(Info(Src::FolderUser)) && IsFolder(Info(Src::FolderCommon)) && !IsFolder(Info(Src::RunUser)), "IsFolder");
  Check(!Info(Src::RunUser).machine && Info(Src::RunMachine).machine && Info(Src::RunMachine32).machine &&
            !Info(Src::FolderUser).machine && Info(Src::FolderCommon).machine,
        "machine sources");
  Check(std::wstring_view(Info(Src::RunMachine32).approved).ends_with(L"\\StartupApproved\\Run32"), "32-bit Run is approved in Run32");
}

void TestIds() {
  std::wstring name;
  Check(MakeId(Info(Src::RunUser), L"Steam") == L"run-user:Steam", "MakeId");
  Check(ParseId(L"run-user:Steam", name) == &Info(Src::RunUser) && name == L"Steam", "ParseId: Run");
  Check(ParseId(L"run-machine32:A:B\\C", name) == &Info(Src::RunMachine32) && name == L"A:B\\C",
        "ParseId: a value name may have colons and backslashes");
  Check(ParseId(L"folder-common:Tool.lnk", name) == &Info(Src::FolderCommon) && name == L"Tool.lnk", "ParseId: folder");
  Check(!ParseId(L"folder-user:..\\x.lnk", name) && !ParseId(L"folder-user:a/b", name) && !ParseId(L"folder-user:..", name),
        "ParseId: no other folder");
  Check(ParseId(L"task:\\Vendor\\Updater", name) == &Info(Src::Task) && name == L"\\Vendor\\Updater", "ParseId: task");
  Check(!ParseId(L"task:Updater", name) && !ParseId(L"task:\\", name), "ParseId: a task path starts at the root");
  Check(!ParseId(L"run-user:", name) && !ParseId(L"nothing:x", name) && !ParseId(L"run-user", name) && !ParseId(L"", name),
        "ParseId: nothing");
  Check(TitleFor(Info(Src::FolderUser), L"Tool.LNK") == L"Tool" && TitleFor(Info(Src::FolderUser), L"go.bat") == L"go.bat" &&
            TitleFor(Info(Src::FolderUser), L".lnk") == L".lnk",
        "TitleFor: shortcuts lose .lnk");
  Check(TitleFor(Info(Src::Task), L"\\Vendor\\Updater") == L"Updater" && TitleFor(Info(Src::RunUser), L"a.lnk") == L"a.lnk",
        "TitleFor: tasks lose their folder");
  Check(TaskFolder(L"\\Microsoft\\Windows\\X") == L"\\Microsoft\\Windows" && TaskFolder(L"\\Y") == L"\\", "TaskFolder");
  Check(TaskName(L"\\Vendor\\Update/Check") == L"Update/Check" && TaskName(L"\\Y") == L"Y" &&
            TitleFor(Info(Src::Task), L"\\A\\B/C") == L"B/C",
        "TaskName: only backslashes separate folders");
  Check(IsWindowsTask(L"\\Microsoft\\Windows\\X") && IsWindowsTask(L"\\MICROSOFT\\Office\\Y") && !IsWindowsTask(L"\\MicrosoftEdgeUpdate") &&
            !IsWindowsTask(L"\\Vendor\\Microsoft\\x"),
        "IsWindowsTask");
}

void TestApproved() {
  const uint8_t on2[12] = {2}, on6[12] = {6};
  const uint8_t off[12] = {3, 0, 0, 0, 0x23, 0xa2, 0x2d, 0x9b, 0x86, 0x92, 0xdc, 0x01};
  Check(ApprovedOn(on2, 12) && ApprovedOn(on6, 12) && !ApprovedOn(off, 12) && ApprovedOn(nullptr, 0), "ApprovedOn");
  Check(ApprovedSince(off, 12) == 0x01dc92869b2da223ull && ApprovedSince(on2, 12) == 0 && ApprovedSince(off, 4) == 0,
        "ApprovedSince");
  const auto v = ApprovedValue(false, 0x01dc92869b2da223ull);
  Check(std::equal(v.begin(), v.end(), off), "ApprovedValue: off is 03 and the time, as Task Manager writes");
  const auto w = ApprovedValue(true, 0x01dc92869b2da223ull);
  Check(w[0] == 2 && std::all_of(w.begin() + 1, w.end(), [](uint8_t b) { return b == 0; }), "ApprovedValue: on is 02 and zeros");
  // 2026-01-01T00:00:00Z
  Check(UnixMs(0) == 0 && UnixMs(134116992000000000ull) == 1767225600000ull, "UnixMs");
}

void TestCommands() {
  const auto none = Files({});
  Check(Is(SplitCommand(L"\"C:\\Program Files\\A\\a.exe\" --min -x", none), L"C:\\Program Files\\A\\a.exe", L"--min -x"),
        "SplitCommand: quoted");
  Check(Is(SplitCommand(L"  \"C:\\a b\\a.exe\"", none), L"C:\\a b\\a.exe", L""), "SplitCommand: quoted, nothing after");
  Check(Is(SplitCommand(L"\"C:\\a b\\a.exe", none), L"C:\\a b\\a.exe", L""), "SplitCommand: unclosed quote");
  Check(Is(SplitCommand(L"D:\\overwolf\\Launcher.exe -silent", none), L"D:\\overwolf\\Launcher.exe", L"-silent"),
        "SplitCommand: unquoted, up to .exe");
  const auto pf = Files({L"C:\\Program Files\\A\\a.exe"});
  Check(Is(SplitCommand(L"C:\\Program Files\\A\\a.exe --x", pf), L"C:\\Program Files\\A\\a.exe", L"--x"),
        "SplitCommand: unquoted with spaces, as CreateProcess finds it");
  Check(Is(SplitCommand(L"C:\\Program Files\\A\\a --x", pf), L"C:\\Program Files\\A\\a.exe", L"--x"),
        "SplitCommand: .exe added");
  const auto both = Files({L"C:\\Program", L"C:\\Program Files\\A\\a.exe"});
  Check(Is(SplitCommand(L"C:\\Program Files\\A\\a.exe", both), L"C:\\Program", L"Files\\A\\a.exe"),
        "SplitCommand: the shortest that exists wins, as in CreateProcess");
  Check(Is(SplitCommand(L"C:\\Program Files\\Gone\\gone.exe /s", none), L"C:\\Program Files\\Gone\\gone.exe", L"/s"),
        "SplitCommand: missing, with spaces: up to .exe");
  Check(Is(SplitCommand(L"C:\\x\\run.exec.exe a", none), L"C:\\x\\run.exec.exe", L"a"), "SplitCommand: .exe must end a word");
  Check(Is(SplitCommand(L"C:\\tools\\go.cmd now", none), L"C:\\tools\\go.cmd", L"now"), "SplitCommand: first word");
  Check(Is(SplitCommand(L"   ", none), L"", L"") && Is(SplitCommand(L"", none), L"", L""), "SplitCommand: empty");
  Check(Is(SplitCommand(L"steam://rungameid/1", none), L"steam://rungameid/1", L""), "SplitCommand: a URL");

  Check(IsRundll32(L"C:\\Windows\\system32\\RUNDLL32.EXE") && IsRundll32(L"rundll32") && !IsRundll32(L"rundll.exe"), "IsRundll32");
  Check(Rundll32Dll(L"shell32.dll,Control_RunDLL x") == L"shell32.dll", "Rundll32Dll");
  Check(Rundll32Dll(L"/d acproxy.dll,PerformAutochkOperations") == L"acproxy.dll", "Rundll32Dll: switches skipped");
  Check(Rundll32Dll(L"\"C:\\Program Files\\x\\y.dll\",Run") == L"C:\\Program Files\\x\\y.dll", "Rundll32Dll: quoted");
  Check(Rundll32Dll(L"C:\\Program Files\\x\\y.dll,Run") == L"C:\\Program Files\\x\\y.dll", "Rundll32Dll: spaces, unquoted");
  Check(Rundll32Dll(L"").empty() && Rundll32Dll(L"/d").empty(), "Rundll32Dll: none");
}

void TestJson() {
  Item it;
  it.src = &Info(Src::RunUser);
  it.name = it.title = L"Te\"st";
  it.cmd = L"\"C:\\a.exe\" -x";
  it.file = L"C:\\a.exe";
  it.on = false;
  it.since = 1767225600000ull;
  it.icon = 2;
  const std::wstring j = ItemJson(it);
  Check(j.starts_with(L"{\"id\":\"run-user:Te\\\"st\",\"src\":\"run-user\",\"name\":\"Te\\\"st\""), "ItemJson: id, source, name");
  Check(j.find(L"\"on\":false") != std::wstring::npos && j.find(L"\"since\":1767225600000") != std::wstring::npos &&
            j.find(L"\"icon\":2") != std::wstring::npos && j.find(L"\"cmd\":\"\\\"C:\\\\a.exe\\\" -x\"") != std::wstring::npos,
        "ItemJson: fields");
  Check(j.find(L"trigger") == std::wstring::npos && j.ends_with(L"}"), "ItemJson: no task fields for Run");
  it.src = &Info(Src::Task);
  it.trigger = L"logon";
  it.windows = true;
  it.icon = -1;
  const std::wstring t = ItemJson(it);
  Check(t.find(L"\"trigger\":\"logon\"") != std::wstring::npos && t.find(L"\"windows\":true") != std::wstring::npos &&
            t.find(L"\"icon\":-1") != std::wstring::npos,
        "ItemJson: task fields");
  Check(ListJson({}, {}, true) == L"{\"type\":\"items\",\"admin\":true,\"icons\":[],\"items\":[]}", "ListJson: empty");
  const std::wstring l = ListJson({it, it}, {L"data:a", L"data:b"}, false);
  Check(l.find(L"\"icons\":[\"data:a\",\"data:b\"],\"items\":[{") != std::wstring::npos && l.ends_with(L"}]}"), "ListJson");
}

}  // namespace

int main() {
  TestText();
  TestSources();
  TestIds();
  TestApproved();
  TestCommands();
  TestJson();
  std::printf("%d passed, %d failed\n", g_passed, g_failed);
  return g_failed ? 1 : 0;
}
