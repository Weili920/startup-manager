# 開機啟動管理（startup-manager）

一個清單看所有開機會執行的東西（登錄檔 Run 機碼、啟動資料夾、登入／開機觸發的排程工作），停用不刪除、標出程式已不存在的項目。功能與規則見 [docs/PLAN.md](docs/PLAN.md)。

## 結構
- `src/core.h`：純邏輯，不碰 Windows API：各來源的位置（`kSources`，順序要和 `Src` 一致）、項目 id（`<來源>:<名稱>`，`ParseId` 擋掉含資料夾的檔名）、StartupApproved 值的讀寫、拆命令列（`SplitCommand` 照 CreateProcess 的規則，`isFile` 由呼叫端給）、rundll32 的 DLL、送給頁面的 JSON。`tests/core_test.cpp` 測它，能放這裡的就放這裡
- `src/main.cpp`：視窗、WebView2、讀清單、停用／啟用／刪除、提權重開
  - 清單在自己的執行緒讀（`ListThread`，STA），一次只跑一個；讀的時候又有變更（`g_listAgain`）就丟掉這次結果重讀。圖示和版本資訊快取在 `g_facts`，只有清單執行緒碰
  - 頁面的訊息一律先 `PostMessage(kRequestMsg)` 再在 `Handle()` 處理；`set`／`delete` 先回 `done`／`failed` 再重讀清單
  - 鎖頭：HKLM 和所有使用者的啟動資料夾看是否提權；排程工作用 `CanChange`（工作的安全描述元對本程式 token 做 AccessCheck）
  - 提權後的 WebView2 資料夾是 `%LOCALAPPDATA%\StartupManager\Admin`：和剛關掉的未提權那份共用會失敗
  - 新增訊息動詞兩邊（`Handle()` 和頁面的 `send`）都要改，PLAN.md 最後一段一起改
- `src/ui.html`：整個介面
  - 純函式區是 `// ---------- core (pure: no DOM) ----------` 到 `// ---------- page ----------`，`tests/core.test.js` 測它（設定、字表、篩選、搜尋、分組排序、執行時機文字）
  - 清單每次整個重畫（幾十項），`render()` 會保留捲動位置和焦點（靠元素的 `data-key`）
  - 頁面先切換開關（`S.pending`），`done` 後等下一份清單才清掉，避免開關閃回去
  - 沒有 `chrome.webview` 時用 `fakeHost` 的假資料（網址加 `#zh` 說中文、`#admin` 當系統管理員）
  - `--chrome` 色要和 main.cpp 的 `kDarkChrome`／`kLightChrome` 一致
- `res/app.ico`：藍色圓角方塊、白色電源符號，`tools/make-icon.ps1` 產生
- 資料在 `%LOCALAPPDATA%\StartupManager`：`settings.json`（頁面寫）、`window.bin`、`EBWebView\`、`Admin\EBWebView\`

## 建置與驗證
- 建置 → `out\startup-manager.exe`（約 360 KB）；視窗類別 `Weili920.StartupManager`
- 測試：`node tests/core.test.js`、`build.ps1 -Test`（`tests/core_test.cpp`）
- headless 截圖：副本注入 `setTimeout` 呼叫 `S.open.add(id); render()`、`openSettings()`、`askDelete(...)`、`openMenu(item, { anchor })` 造畫面。截選單要把副本裡 `resize` 和 `blur` 的 `closeMenu` 拿掉
- 實際 exe：遠端除錯在頁面裡點開關、選單、對話框按鈕，再用 PowerShell 看登錄值、檔案、排程工作
  - 使用者自己的啟動項是真的：只動自己建的測試項目（v0.1 用 `SMTest` 開頭：HKCU Run 兩個值、使用者啟動資料夾一個捷徑、`\SMTest\` 底下一個登入觸發的工作，非系統管理員就建得起來），測完刪掉，並對一次 StartupApproved 值沒被改
  - 測完刪掉 `%LOCALAPPDATA%\StartupManager`
  - 提權重開（UAC）、開啟檔案位置、內容對話框只能請使用者手動測

## 慣例
- 介面語言：英文和繁體中文（預設跟隨 Windows 慣用語言清單第一個，設定可切換），2026-12-15 決定
  - 頁面的字放 ui.html core 的 `WORDS`（兩種語言鍵要一致，測試會檢查；標記用到的鍵也會檢查），用 `tr()`，巢狀的用 `tr('filters.on')`；標記裡的字用 `data-t`／`data-tip`／`data-ph`，`applyLanguage()` 重填
  - main.cpp 自己說的字（WebView2 錯誤）放 `Words`（`kEnglish`／`kChinese`）；錯誤訊息用 Windows 自己的（`ErrorText`）
  - 程式名稱跟著語言：Startup Manager／開機啟動管理；app.rc 的 FileDescription 固定 Startup Manager
- 數字、十六進位字串用 `core::Num`／`core::Hex`（exe 不用 printf 家族）
