#include <windows.h>
#include <shellapi.h>
#include <wbemidl.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <fstream>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

#pragma comment(lib, "user32.lib")
#pragma comment(lib, "shell32.lib")
#pragma comment(lib, "ole32.lib")
#pragma comment(lib, "oleaut32.lib")
#pragma comment(lib, "wbemuuid.lib")

namespace
{

    constexpr UINT WM_TRAYICON = WM_APP + 1;
    constexpr UINT WM_SIMULATE_RCLICK = WM_APP + 2; // 延迟右键点击模拟
    constexpr UINT ID_TRAY_EXIT = 1001;
    constexpr UINT ID_TRAY_SETTINGS = 1002;
    constexpr wchar_t kClassName[] = L"CapsCursorWnd";
    constexpr wchar_t kMutexName[] = L"CapMouseTools_CapsCursor";

    // Simple file logger for diagnostics (brightness, hooks, etc.)
    // Rotates the log when it grows too large to avoid filling the disk.
    void WriteLog(const std::wstring &message)
    {
        wchar_t exePath[MAX_PATH];
        if (GetModuleFileNameW(nullptr, exePath, MAX_PATH) == 0)
            return;
        std::wstring path(exePath);
        path = path.substr(0, path.find_last_of(L"\\/") + 1) + L"Capscursor-debug.log";

        HANDLE hFile = CreateFileW(path.c_str(), FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE,
                                   nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (hFile == INVALID_HANDLE_VALUE)
            return;

        // Rotate log if it exceeds 2 MB to prevent unbounded growth.
        LARGE_INTEGER size{};
        if (GetFileSizeEx(hFile, &size) && size.QuadPart > 2 * 1024 * 1024)
        {
            CloseHandle(hFile);
            hFile = CreateFileW(path.c_str(), GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE,
                                nullptr, TRUNCATE_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
            if (hFile == INVALID_HANDLE_VALUE)
                return;
        }

        SYSTEMTIME st{};
        GetLocalTime(&st);
        wchar_t timeBuf[128];
        int timeLen = swprintf_s(timeBuf, L"[%04u-%02u-%02u %02u:%02u:%02u.%03u] ",
                                 st.wYear, st.wMonth, st.wDay,
                                 st.wHour, st.wMinute, st.wSecond, st.wMilliseconds);
        if (timeLen > 0) {
            DWORD written = 0;
            WriteFile(hFile, timeBuf, static_cast<DWORD>(timeLen * sizeof(wchar_t)), &written, nullptr);
            WriteFile(hFile, message.c_str(), static_cast<DWORD>(message.size() * sizeof(wchar_t)), &written, nullptr);
            const wchar_t newline[] = L"\r\n";
            WriteFile(hFile, newline, sizeof(newline) - sizeof(wchar_t), &written, nullptr);
            FlushFileBuffers(hFile);
        }
        CloseHandle(hFile);
    }

    HHOOK g_hHook = nullptr;
    HWND g_hWnd = nullptr;
    NOTIFYICONDATAW g_nid = {};
    UINT WM_TASKBAR_CREATED = 0;

    // Hook thread - runs in a dedicated thread so the main thread can
    // block in TrackPopupMenu without stalling keyboard processing.
    std::thread g_hookThread;
    std::atomic<bool> g_hookRunning{false};
    HINSTANCE g_hHookInstance = nullptr;
    HANDLE g_hookExitEvent = nullptr;

    bool g_capsDown = false;
    bool g_capsUsed = false;
    bool g_laltDown = false;
    DWORD g_capsDownTick = 0;

    // ---------------------------------------------------------------------------
    // SendInput helpers
    // ---------------------------------------------------------------------------
    void PushKey(std::vector<INPUT> &seq, WORD vk, bool up = false)
    {
        INPUT in{};
        in.type = INPUT_KEYBOARD;
        in.ki.wVk = vk;
        in.ki.wScan = 0;
        in.ki.dwFlags = up ? KEYEVENTF_KEYUP : 0;
        in.ki.time = 0;
        in.ki.dwExtraInfo = 0;
        seq.push_back(in);
    }

    void PushSingle(std::vector<INPUT> &seq, WORD vk, int count = 1)
    {
        for (int i = 0; i < count; ++i)
        {
            PushKey(seq, vk, false);
            PushKey(seq, vk, true);
        }
    }

    void PushWithModifier(std::vector<INPUT> &seq, WORD mod, WORD vk, int count = 1)
    {
        PushKey(seq, mod, false);
        for (int i = 0; i < count; ++i)
        {
            PushKey(seq, vk, false);
            PushKey(seq, vk, true);
        }
        PushKey(seq, mod, true);
    }

    void PushWithTwoModifiers(std::vector<INPUT> &seq, WORD mod1, WORD mod2, WORD vk, int count = 1)
    {
        PushKey(seq, mod1, false);
        PushKey(seq, mod2, false);
        for (int i = 0; i < count; ++i)
        {
            PushKey(seq, vk, false);
            PushKey(seq, vk, true);
        }
        PushKey(seq, mod2, true);
        PushKey(seq, mod1, true);
    }

    void FlushInput(std::vector<INPUT> &seq)
    {
        if (!seq.empty())
        {
            SendInput(static_cast<UINT>(seq.size()), seq.data(), sizeof(INPUT));
            seq.clear();
        }
    }

    // 发送一个 Unicode 字符（用于输入括号、引号等任意字符，与键盘布局无关）
    void PushUnicodeChar(std::vector<INPUT> &seq, wchar_t ch)
    {
        INPUT in{};
        in.type = INPUT_KEYBOARD;
        in.ki.wVk = 0;
        in.ki.wScan = ch;
        in.ki.dwFlags = KEYEVENTF_UNICODE;
        in.ki.time = 0;
        in.ki.dwExtraInfo = 0;
        seq.push_back(in);

        INPUT up = in;
        up.ki.dwFlags = KEYEVENTF_UNICODE | KEYEVENTF_KEYUP;
        seq.push_back(up);
    }

    void PushUnicodeString(std::vector<INPUT> &seq, const std::wstring &s)
    {
        for (wchar_t ch : s)
            PushUnicodeChar(seq, ch);
    }

    // ---------------------------------------------------------------------------
    // Clipboard helpers - 用于"包裹选中文本"功能：通过 Ctrl+C 探测选区
    // ---------------------------------------------------------------------------
    bool ClipboardHasText()
    {
        if (!OpenClipboard(nullptr))
            return false;
        bool has = IsClipboardFormatAvailable(CF_UNICODETEXT) != 0;
        CloseClipboard();
        return has;
    }

    std::wstring ClipboardGetText()
    {
        if (!OpenClipboard(nullptr))
            return {};
        HANDLE h = GetClipboardData(CF_UNICODETEXT);
        if (!h)
        {
            CloseClipboard();
            return {};
        }
        wchar_t *p = static_cast<wchar_t *>(GlobalLock(h));
        std::wstring out = p ? p : L"";
        GlobalUnlock(h);
        CloseClipboard();
        return out;
    }

    bool ClipboardSetText(const std::wstring &text)
    {
        if (!OpenClipboard(nullptr))
            return false;
        EmptyClipboard();
        HGLOBAL h = GlobalAlloc(GMEM_MOVEABLE, (text.size() + 1) * sizeof(wchar_t));
        if (!h)
        {
            CloseClipboard();
            return false;
        }
        wchar_t *p = static_cast<wchar_t *>(GlobalLock(h));
        if (p)
        {
            wmemcpy(p, text.c_str(), text.size() + 1);
            GlobalUnlock(h);
            SetClipboardData(CF_UNICODETEXT, h);
        }
        else
        {
            GlobalFree(h);
        }
        CloseClipboard();
        return true;
    }

    // 探测当前焦点控件是否有选中文本，并取出选区内容。
    // 副作用：临时清空剪贴板、发送 Ctrl+C；调用方负责恢复剪贴板原内容。
    // 返回值：true 表示有选中文本（selected 写入内容），false 表示无选中。
    bool DetectSelectionViaClipboard(std::vector<INPUT> &seq, std::wstring &selected)
    {
        selected.clear();

        // 清空剪贴板，确保后续能判断 Ctrl+C 是否真的复制了东西
        if (OpenClipboard(nullptr))
        {
            EmptyClipboard();
            CloseClipboard();
        }

        // 发送 Ctrl+C
        PushWithModifier(seq, VK_CONTROL, 'C');
        FlushInput(seq);

        // 等待剪贴板更新，最多 ~200ms
        for (int i = 0; i < 20; ++i)
        {
            if (ClipboardHasText())
            {
                selected = ClipboardGetText();
                return !selected.empty();
            }
            Sleep(10);
        }
        return false;
    }

    // ---------------------------------------------------------------------------
    // Actions - raw function pointers for zero-overhead dispatch
    // ---------------------------------------------------------------------------
    using ActionFn = void (*)(std::vector<INPUT> &);

    void ActMoveUp1(std::vector<INPUT> &seq) { PushSingle(seq, VK_UP, 1); }
    void ActMoveDown1(std::vector<INPUT> &seq) { PushSingle(seq, VK_DOWN, 1); }
    void ActMoveLeft1(std::vector<INPUT> &seq) { PushSingle(seq, VK_LEFT, 1); }
    void ActMoveRight1(std::vector<INPUT> &seq) { PushSingle(seq, VK_RIGHT, 1); }
    void ActMoveWordLeft1(std::vector<INPUT> &seq) { PushWithModifier(seq, VK_CONTROL, VK_LEFT, 1); }
    void ActMoveWordRight1(std::vector<INPUT> &seq) { PushWithModifier(seq, VK_CONTROL, VK_RIGHT, 1); }
    void ActHome(std::vector<INPUT> &seq) { PushSingle(seq, VK_HOME); }
    void ActEnd(std::vector<INPUT> &seq) { PushSingle(seq, VK_END); }
    void ActBackspace(std::vector<INPUT> &seq) { PushSingle(seq, VK_BACK); }
    void ActDelete(std::vector<INPUT> &seq) { PushSingle(seq, VK_DELETE); }
    void ActDeleteLine(std::vector<INPUT> &seq)
    {
        PushSingle(seq, VK_END);
        PushWithModifier(seq, VK_SHIFT, VK_HOME);
        PushSingle(seq, VK_BACK);
    }

    // LAlt enhanced movement
    void ActMoveUp3(std::vector<INPUT> &seq) { PushSingle(seq, VK_UP, 3); }
    void ActMoveDown3(std::vector<INPUT> &seq) { PushSingle(seq, VK_DOWN, 3); }
    void ActMoveLeft5(std::vector<INPUT> &seq) { PushSingle(seq, VK_LEFT, 5); }
    void ActMoveRight5(std::vector<INPUT> &seq) { PushSingle(seq, VK_RIGHT, 5); }
    void ActMoveWordLeft3(std::vector<INPUT> &seq) { PushWithModifier(seq, VK_CONTROL, VK_LEFT, 3); }
    void ActMoveWordRight3(std::vector<INPUT> &seq) { PushWithModifier(seq, VK_CONTROL, VK_RIGHT, 3); }
    void ActPageBegin(std::vector<INPUT> &seq) { PushWithModifier(seq, VK_CONTROL, VK_HOME); }
    void ActPageEnd(std::vector<INPUT> &seq) { PushWithModifier(seq, VK_CONTROL, VK_END); }

    // LAlt enhanced selection
    void ActSelectUp3(std::vector<INPUT> &seq) { PushWithModifier(seq, VK_SHIFT, VK_UP, 3); }
    void ActSelectDown3(std::vector<INPUT> &seq) { PushWithModifier(seq, VK_SHIFT, VK_DOWN, 3); }
    void ActSelectLeft5(std::vector<INPUT> &seq) { PushWithModifier(seq, VK_SHIFT, VK_LEFT, 5); }
    void ActSelectRight5(std::vector<INPUT> &seq) { PushWithModifier(seq, VK_SHIFT, VK_RIGHT, 5); }
    void ActSelectUp30(std::vector<INPUT> &seq) { PushWithModifier(seq, VK_SHIFT, VK_UP, 30); }
    void ActSelectDown30(std::vector<INPUT> &seq) { PushWithModifier(seq, VK_SHIFT, VK_DOWN, 30); }
    void ActSelectWordLeft3(std::vector<INPUT> &seq) { PushWithTwoModifiers(seq, VK_SHIFT, VK_CONTROL, VK_LEFT, 3); }
    void ActSelectWordRight3(std::vector<INPUT> &seq) { PushWithTwoModifiers(seq, VK_SHIFT, VK_CONTROL, VK_RIGHT, 3); }
    void ActSelectCurrentLine(std::vector<INPUT> &seq)
    {
        PushSingle(seq, VK_HOME);
        PushWithModifier(seq, VK_SHIFT, VK_END);
    }
    void ActSelectToPageTop(std::vector<INPUT> &seq) { PushWithTwoModifiers(seq, VK_CONTROL, VK_SHIFT, VK_HOME); }
    void ActSelectToPageBottom(std::vector<INPUT> &seq) { PushWithTwoModifiers(seq, VK_CONTROL, VK_SHIFT, VK_END); }

    // Fast movement / large-range jumps
    void ActMoveUp5(std::vector<INPUT> &seq) { PushSingle(seq, VK_UP, 5); }
    void ActMoveDown5(std::vector<INPUT> &seq) { PushSingle(seq, VK_DOWN, 5); }
    void ActSelectWordRight(std::vector<INPUT> &seq) { PushWithTwoModifiers(seq, VK_SHIFT, VK_CONTROL, VK_RIGHT); }
    void ActSelectDown5(std::vector<INPUT> &seq) { PushWithModifier(seq, VK_SHIFT, VK_DOWN, 5); }

    // Selection (Shift effects)
    void ActSelectUp(std::vector<INPUT> &seq) { PushWithModifier(seq, VK_SHIFT, VK_UP); }
    void ActSelectDown(std::vector<INPUT> &seq) { PushWithModifier(seq, VK_SHIFT, VK_DOWN); }
    void ActSelectLeft(std::vector<INPUT> &seq) { PushWithModifier(seq, VK_SHIFT, VK_LEFT); }
    void ActSelectRight(std::vector<INPUT> &seq) { PushWithModifier(seq, VK_SHIFT, VK_RIGHT); }
    void ActSelectHome(std::vector<INPUT> &seq) { PushWithModifier(seq, VK_SHIFT, VK_HOME); }
    void ActSelectEnd(std::vector<INPUT> &seq) { PushWithModifier(seq, VK_SHIFT, VK_END); }
    void ActSelectWordLeft(std::vector<INPUT> &seq) { PushWithTwoModifiers(seq, VK_SHIFT, VK_CONTROL, VK_LEFT); }

    // Delete enhancement
    void ActDeleteWordBack(std::vector<INPUT> &seq) { PushWithModifier(seq, VK_CONTROL, VK_BACK); }
    void ActDeleteWordForward(std::vector<INPUT> &seq) { PushWithModifier(seq, VK_CONTROL, VK_DELETE); }
    void ActDeleteToLineStart(std::vector<INPUT> &seq)
    {
        PushWithModifier(seq, VK_SHIFT, VK_HOME);
        PushSingle(seq, VK_BACK);
    }
    void ActDeleteToLineEnd(std::vector<INPUT> &seq)
    {
        PushWithModifier(seq, VK_SHIFT, VK_END);
        PushSingle(seq, VK_BACK);
    }
    void ActDeleteToPageStart(std::vector<INPUT> &seq)
    {
        PushWithTwoModifiers(seq, VK_CONTROL, VK_SHIFT, VK_HOME);
        PushSingle(seq, VK_BACK);
    }
    void ActDeleteToPageEnd(std::vector<INPUT> &seq)
    {
        PushWithTwoModifiers(seq, VK_CONTROL, VK_SHIFT, VK_END);
        PushSingle(seq, VK_BACK);
    }
    void ActDeleteAll(std::vector<INPUT> &seq)
    {
        PushWithModifier(seq, VK_CONTROL, 'A');
        PushSingle(seq, VK_DELETE);
    }

    // Window operations
    void ActToggleTransparency(std::vector<INPUT> & /*seq*/)
    {
        HWND hwnd = GetForegroundWindow();
        if (!hwnd)
            return;
        LONG exStyle = GetWindowLongW(hwnd, GWL_EXSTYLE);
        if (exStyle & WS_EX_LAYERED)
        {
            SetWindowLongW(hwnd, GWL_EXSTYLE, exStyle & ~WS_EX_LAYERED);
            RedrawWindow(hwnd, nullptr, nullptr, RDW_ERASE | RDW_INVALIDATE | RDW_FRAME | RDW_ALLCHILDREN);
        }
        else
        {
            SetWindowLongW(hwnd, GWL_EXSTYLE, exStyle | WS_EX_LAYERED);
            SetLayeredWindowAttributes(hwnd, 0, 180, LWA_ALPHA);
        }
    }
    void ActToggleAlwaysOnTop(std::vector<INPUT> & /*seq*/)
    {
        HWND hwnd = GetForegroundWindow();
        if (!hwnd)
            return;
        LONG exStyle = GetWindowLongW(hwnd, GWL_EXSTYLE);
        if (exStyle & WS_EX_TOPMOST)
        {
            SetWindowPos(hwnd, HWND_NOTOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE);
        }
        else
        {
            SetWindowPos(hwnd, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE);
        }
    }
    void ActivateCenterWindow(std::vector<INPUT> & /*seq*/)
    {
        HWND fg = GetForegroundWindow();
        HMONITOR hMon = MonitorFromWindow(fg, MONITOR_DEFAULTTONEAREST);
        MONITORINFO mi = {sizeof(mi)};
        if (!GetMonitorInfoW(hMon, &mi))
            return;
        POINT pt = {
            (mi.rcWork.left + mi.rcWork.right) / 2,
            (mi.rcWork.top + mi.rcWork.bottom) / 2};
        HWND target = WindowFromPoint(pt);
        if (target && target != fg)
        {
            if (IsIconic(target))
                ShowWindow(target, SW_RESTORE);
            SetForegroundWindow(target);
        }
    }
    void ActSendToBottom(std::vector<INPUT> & /*seq*/)
    {
        HWND hwnd = GetForegroundWindow();
        if (hwnd)
        {
            SetWindowPos(hwnd, HWND_BOTTOM, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
        }
    }
    void ActScrollDownLine(std::vector<INPUT> &seq) { PushWithModifier(seq, VK_CONTROL, VK_DOWN); }
    void ActJumpPageTop(std::vector<INPUT> &seq) { PushWithModifier(seq, VK_CONTROL, VK_HOME); }
    void ActJumpPageBottom(std::vector<INPUT> &seq) { PushWithModifier(seq, VK_CONTROL, VK_END); }

    // ---------------------------------------------------------------------------
    // 括号/引号包裹功能
    // 选中文字时：在选区两侧插入配对符号
    // 未选中时：输入配对符号并把光标放在中间
    // 特殊：ActWrapBraces 未选中时不输入配对符号，而是执行"删除到行首"
    // ---------------------------------------------------------------------------
    void ActWrapGeneric(std::vector<INPUT> &seq, const wchar_t *left, const wchar_t *right,
                        bool fallBackToDeleteToLineStart = false)
    {
        // 1. 保存原剪贴板内容（探测选区会清空它）
        bool hadClip = ClipboardHasText();
        std::wstring oldClip = hadClip ? ClipboardGetText() : L"";

        // 2. 探测选区
        std::wstring selected;
        bool hasSel = DetectSelectionViaClipboard(seq, selected);

        if (hasSel)
        {
            // 选中：构造 left+selected+right，粘贴覆盖原选区
            std::wstring wrapped = std::wstring(left) + selected + right;
            ClipboardSetText(wrapped);
            PushWithModifier(seq, VK_CONTROL, 'V');
            FlushInput(seq);
        }
        else if (fallBackToDeleteToLineStart)
        {
            // Caps+[ 未选中：保留原"删至行首"行为
            PushWithModifier(seq, VK_SHIFT, VK_HOME);
            PushSingle(seq, VK_BACK);
            FlushInput(seq);
        }
        else
        {
            // 未选中：输入配对符号，光标回退到中间
            PushUnicodeString(seq, left);
            PushUnicodeString(seq, right);
            FlushInput(seq);
            // 左移 right 字符数，让光标停在中间
            int rightLen = static_cast<int>(wcslen(right));
            if (rightLen > 0)
                PushSingle(seq, VK_LEFT, rightLen);
            FlushInput(seq);
        }

        // 3. 恢复原剪贴板内容（稍作延迟让 Ctrl+V 完成）
        Sleep(50);
        if (hadClip)
            ClipboardSetText(oldClip);
        else if (OpenClipboard(nullptr))
        {
            EmptyClipboard();
            CloseClipboard();
        }
    }

    void ActWrapAngle(std::vector<INPUT> &seq)      { ActWrapGeneric(seq, L"<",  L">"); }
    void ActWrapBrackets(std::vector<INPUT> &seq)   { ActWrapGeneric(seq, L"[",  L"]"); }
    void ActWrapQuotes(std::vector<INPUT> &seq)     { ActWrapGeneric(seq, L"\"", L"\""); }
    void ActWrapParens(std::vector<INPUT> &seq)     { ActWrapGeneric(seq, L"(",  L")"); }
    void ActWrapBraces(std::vector<INPUT> &seq)     { ActWrapGeneric(seq, L"{",  L"}", /*fallBackToDeleteToLineStart=*/true); }

    void ActDoNothing(std::vector<INPUT> & /*seq*/) {}

    // ---------------------------------------------------------------------------
    // Action name → function lookup
    // ---------------------------------------------------------------------------
    const std::unordered_map<std::string, ActionFn> kActionRegistry = {
        {"move_up_1", ActMoveUp1},
        {"move_down_1", ActMoveDown1},
        {"move_left_1", ActMoveLeft1},
        {"move_right_1", ActMoveRight1},
        {"move_word_left_1", ActMoveWordLeft1},
        {"move_word_right_1", ActMoveWordRight1},
        {"home", ActHome},
        {"end", ActEnd},
        {"backspace", ActBackspace},
        {"delete", ActDelete},
        {"delete_line", ActDeleteLine},
        {"move_up_3", ActMoveUp3},
        {"move_down_3", ActMoveDown3},
        {"move_left_5", ActMoveLeft5},
        {"move_right_5", ActMoveRight5},
        {"move_word_left_3", ActMoveWordLeft3},
        {"move_word_right_3", ActMoveWordRight3},
        {"page_begin", ActPageBegin},
        {"page_end", ActPageEnd},
        {"select_up_3", ActSelectUp3},
        {"select_down_3", ActSelectDown3},
        {"select_left_5", ActSelectLeft5},
        {"select_right_5", ActSelectRight5},
        {"select_up_30", ActSelectUp30},
        {"select_down_30", ActSelectDown30},
        {"select_word_left_3", ActSelectWordLeft3},
        {"select_word_right_3", ActSelectWordRight3},
        {"select_current_line", ActSelectCurrentLine},
        {"select_to_page_top", ActSelectToPageTop},
        {"select_to_page_bottom", ActSelectToPageBottom},
        {"move_up_5", ActMoveUp5},
        {"move_down_5", ActMoveDown5},
        {"select_word_right", ActSelectWordRight},
        {"select_down_5", ActSelectDown5},
        {"select_up", ActSelectUp},
        {"select_down", ActSelectDown},
        {"select_left", ActSelectLeft},
        {"select_right", ActSelectRight},
        {"select_home", ActSelectHome},
        {"select_end", ActSelectEnd},
        {"select_word_left", ActSelectWordLeft},
        {"delete_word_back", ActDeleteWordBack},
        {"delete_word_forward", ActDeleteWordForward},
        {"delete_to_line_start", ActDeleteToLineStart},
        {"delete_to_line_end", ActDeleteToLineEnd},
        {"delete_to_page_start", ActDeleteToPageStart},
        {"delete_to_page_end", ActDeleteToPageEnd},
        {"delete_all", ActDeleteAll},
        {"toggle_transparency", ActToggleTransparency},
        {"toggle_always_on_top", ActToggleAlwaysOnTop},
        {"activate_center_window", ActivateCenterWindow},
        {"send_to_bottom", ActSendToBottom},
        {"scroll_down_line", ActScrollDownLine},
        {"jump_page_top", ActJumpPageTop},
        {"jump_page_bottom", ActJumpPageBottom},
        {"wrap_angle", ActWrapAngle},
        {"wrap_braces", ActWrapBraces},
        {"wrap_brackets", ActWrapBrackets},
        {"wrap_quotes", ActWrapQuotes},
        {"wrap_parens", ActWrapParens},
        {"do_nothing", ActDoNothing},
    };

    // ---------------------------------------------------------------------------
    // Key → VK lookup
    // ---------------------------------------------------------------------------
    WORD ParseKeyCode(const std::string &key)
    {
        static const std::unordered_map<std::string, WORD> kMap = {
            {"OEM_1", VK_OEM_1},
            {"OEM_2", VK_OEM_2},
            {"OEM_3", VK_OEM_3},
            {"OEM_4", VK_OEM_4},
            {"OEM_5", VK_OEM_5},
            {"OEM_6", VK_OEM_6},
            {"OEM_7", VK_OEM_7},
            {"OEM_PERIOD", VK_OEM_PERIOD},
            {"OEM_COMMA", VK_OEM_COMMA},
            {"OEM_MINUS", VK_OEM_MINUS},
            {"OEM_PLUS", VK_OEM_PLUS},
            {"BACK", VK_BACK},
            {"TAB", VK_TAB},
            {"SPACE", VK_SPACE},
            {"ENTER", VK_RETURN},
            {"F1", VK_F1},
            {"F2", VK_F2},
            {"F3", VK_F3},
            {"F4", VK_F4},
            {"F5", VK_F5},
            {"F6", VK_F6},
            {"F7", VK_F7},
            {"F8", VK_F8},
            {"F12", VK_F12},
        };
        auto it = kMap.find(key);
        if (it != kMap.end())
            return it->second;
        if (key.size() == 1)
            return static_cast<WORD>(toupper(key[0]));
        return 0;
    }

    // ---------------------------------------------------------------------------
    // Action maps (mutable, loaded from settings.json)
    // ---------------------------------------------------------------------------
    std::unordered_map<WORD, ActionFn> g_basicActions;
    std::unordered_map<WORD, ActionFn> g_laltActions;
    std::mutex g_actionMutex;

    // Hardcoded defaults
    const std::unordered_map<std::string, std::string> kDefaultBasic = {
        {"E", "move_up_1"},
        {"D", "move_down_1"},
        {"S", "move_left_1"},
        {"F", "move_right_1"},
        {"A", "move_word_left_1"},
        {"G", "move_word_right_1"},
        {"P", "home"},
        {"OEM_1", "end"},
        {"W", "backspace"},
        {"R", "delete"},
        {"BACK", "delete_line"},
        {"Y", "move_up_5"},
        {"B", "move_down_5"},
        {"N", "select_word_right"},
        {"M", "select_down_5"},
        {"I", "select_up"},
        {"K", "select_down"},
        {"J", "select_left"},
        {"L", "select_right"},
        {"U", "select_home"},
        {"O", "select_end"},
        {"H", "select_word_left"},
        {"OEM_PERIOD", "select_word_right"},
        {"OEM_4", "wrap_braces"},
        {"OEM_6", "wrap_brackets"},
        {"OEM_7", "wrap_quotes"},
        {"OEM_COMMA", "wrap_angle"},
        {"9", "wrap_parens"},
        {"OEM_2", "delete_to_line_end"},
        {"F4", "toggle_transparency"},
        {"F6", "toggle_always_on_top"},
        {"TAB", "do_nothing"},
    };

    const std::unordered_map<std::string, std::string> kDefaultLAlt = {
        {"E", "move_up_3"},
        {"D", "move_down_3"},
        {"S", "move_left_5"},
        {"F", "move_right_5"},
        {"A", "move_word_left_3"},
        {"G", "move_word_right_3"},
        {"P", "page_begin"},
        {"OEM_1", "page_end"},
        {"I", "select_up_3"},
        {"K", "select_down_3"},
        {"J", "select_left_5"},
        {"L", "select_right_5"},
        {"Y", "select_up_30"},
        {"N", "select_down_30"},
        {"H", "select_word_left_3"},
        {"OEM_PERIOD", "select_word_right_3"},
        {"OEM_COMMA", "select_current_line"},
        {"U", "select_to_page_top"},
        {"O", "select_to_page_bottom"},
        {"W", "delete_word_back"},
        {"R", "delete_word_forward"},
        {"OEM_4", "delete_to_page_start"},
        {"OEM_2", "delete_to_page_end"},
        {"BACK", "delete_all"},
        {"Q", "activate_center_window"},
        {"Z", "send_to_bottom"},
        {"B", "scroll_down_line"},
        {"OEM_MINUS", "jump_page_top"},
        {"OEM_PLUS", "jump_page_bottom"},
    };

    // ---------------------------------------------------------------------------
    // Settings file helpers
    // ---------------------------------------------------------------------------
    std::wstring GetSettingsPath()
    {
        wchar_t path[MAX_PATH];
        GetModuleFileNameW(nullptr, path, MAX_PATH);
        std::wstring dir(path);
        dir = dir.substr(0, dir.find_last_of(L"\\/") + 1);
        return dir + L"settings.json";
    }

    void BuildActionFromConfig(const std::unordered_map<std::string, std::string> &config,
                               std::unordered_map<WORD, ActionFn> &out)
    {
        out.clear();
        for (const auto &[key, actionName] : config)
        {
            WORD vk = ParseKeyCode(key);
            if (vk == 0)
                continue;
            auto it = kActionRegistry.find(actionName);
            if (it != kActionRegistry.end())
            {
                out[vk] = it->second;
            }
        }
    }

    // ---------------------------------------------------------------------------
    // Simple JSON parser (no dependencies)
    // ---------------------------------------------------------------------------
    std::string ReadFileAsString(const std::wstring &path)
    {
        std::ifstream f(path.c_str(), std::ios::binary);
        if (!f)
            return {};
        return std::string(std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>());
    }

    // 单条手势规则
    struct GestureRule
    {
        int id = 0;
        std::string gesture; // "上"/"下"/"左"/"右"/"左上"/"右上"/"左下"/"右下"
        std::string action;  // action id: copy/paste/cut/back/forward/close/minimize/maximize/esc/close_similar
        bool enabled = true;
    };

    // 应用规则：针对特定进程覆盖某方向的手势动作
    struct AppRule
    {
        int id = 0;
        std::string process;  // 进程名（小写）
        std::string gesture;
        std::string action;
        bool enabled = true;
    };

    struct SettingsJson
    {
        std::unordered_map<std::string, std::string> basic;
        std::unordered_map<std::string, std::string> lalt;
        std::unordered_map<std::string, std::string> edge; // left/right/width
        std::unordered_map<std::string, std::string> gesture; // trailColor/successColor/lineWidth
        std::vector<GestureRule> gestures;
        std::vector<AppRule> appRules;          // 应用规则
        std::vector<std::string> blocklist;     // 全局屏蔽进程列表
    };

    // Simple JSON helpers that tolerate whitespace and escape sequences.
    // Keeps the project dependency-free.

    void SkipJsonWs(const std::string &s, size_t &i)
    {
        while (i < s.size() && (s[i] == ' ' || s[i] == '\t' || s[i] == '\n' || s[i] == '\r')) ++i;
    }

    std::string ParseJsonString(const std::string &s, size_t &i)
    {
        SkipJsonWs(s, i);
        if (i >= s.size() || s[i] != '"') return {};
        ++i;
        std::string out;
        while (i < s.size())
        {
            char c = s[i++];
            if (c == '"') return out;
            if (c == '\\' && i < s.size())
            {
                char esc = s[i++];
                switch (esc)
                {
                    case '"': out += '"'; break;
                    case '\\': out += '\\'; break;
                    case '/': out += '/'; break;
                    case 'b': out += '\b'; break;
                    case 'f': out += '\f'; break;
                    case 'n': out += '\n'; break;
                    case 'r': out += '\r'; break;
                    case 't': out += '\t'; break;
                    default: out += esc; break;
                }
            }
            else
            {
                out += c;
            }
        }
        return {}; // unterminated string
    }

    bool ParseJsonStringObject(const std::string &s, size_t &i, std::unordered_map<std::string, std::string> &out)
    {
        SkipJsonWs(s, i);
        if (i >= s.size() || s[i] != '{') return false;
        ++i;
        while (true)
        {
            SkipJsonWs(s, i);
            if (i < s.size() && s[i] == '}') { ++i; return true; }
            std::string key = ParseJsonString(s, i);
            SkipJsonWs(s, i);
            if (i >= s.size() || s[i] != ':') return false;
            ++i;
            std::string value = ParseJsonString(s, i);
            if (!key.empty()) out[key] = value;
            SkipJsonWs(s, i);
            if (i < s.size() && s[i] == ',') { ++i; continue; }
            if (i < s.size() && s[i] == '}') { ++i; return true; }
            return false;
        }
    }

    // 解析手势规则数组：[{ "id":1, "gesture":"上", "action":"copy", "enabled":true }, ...]
    // SkipJsonValue 定义在下方，此处前向声明
    void SkipJsonValue(const std::string &s, size_t &i);
    std::vector<GestureRule> ParseGestures(const std::string &s, size_t &i)
    {
        std::vector<GestureRule> out;
        SkipJsonWs(s, i);
        if (i >= s.size() || s[i] != '[') return out;
        ++i;
        while (true)
        {
            SkipJsonWs(s, i);
            if (i < s.size() && s[i] == ']') { ++i; return out; }
            if (i >= s.size() || s[i] != '{') { return out; }
            ++i;
            GestureRule r{};
            while (true)
            {
                SkipJsonWs(s, i);
                if (i < s.size() && s[i] == '}') { ++i; break; }
                std::string key = ParseJsonString(s, i);
                SkipJsonWs(s, i);
                if (i >= s.size() || s[i] != ':') return out;
                ++i;
                SkipJsonWs(s, i);
                if (key == "id")
                {
                    std::string num;
                    while (i < s.size() && (isdigit((unsigned char)s[i]) || s[i] == '-'))
                        num += s[i++];
                    try { r.id = std::stoi(num); } catch (...) {}
                }
                else if (key == "gesture" || key == "action")
                {
                    std::string v = ParseJsonString(s, i);
                    if (key == "gesture") r.gesture = v;
                    else r.action = v;
                }
                else if (key == "enabled")
                {
                    if (i + 4 <= s.size() && s.compare(i, 4, "true") == 0) { r.enabled = true; i += 4; }
                    else if (i + 5 <= s.size() && s.compare(i, 5, "false") == 0) { r.enabled = false; i += 5; }
                    else SkipJsonValue(s, i);
                }
                else
                {
                    SkipJsonValue(s, i);
                }
                SkipJsonWs(s, i);
                if (i < s.size() && s[i] == ',') { ++i; continue; }
                if (i < s.size() && s[i] == '}') { ++i; break; }
            }
            out.push_back(r);
            SkipJsonWs(s, i);
            if (i < s.size() && s[i] == ',') { ++i; continue; }
            if (i < s.size() && s[i] == ']') { ++i; return out; }
        }
        return out;
    }

    // 解析应用规则数组
    std::vector<AppRule> ParseAppRules(const std::string &s, size_t &i)
    {
        std::vector<AppRule> out;
        SkipJsonWs(s, i);
        if (i >= s.size() || s[i] != '[') return out;
        ++i;
        while (true)
        {
            SkipJsonWs(s, i);
            if (i < s.size() && s[i] == ']') { ++i; return out; }
            if (i >= s.size() || s[i] != '{') { return out; }
            ++i;
            AppRule r{};
            while (true)
            {
                SkipJsonWs(s, i);
                if (i < s.size() && s[i] == '}') { ++i; break; }
                std::string key = ParseJsonString(s, i);
                SkipJsonWs(s, i);
                if (i >= s.size() || s[i] != ':') return out;
                ++i;
                SkipJsonWs(s, i);
                if (key == "id")
                {
                    std::string num;
                    while (i < s.size() && (isdigit((unsigned char)s[i]) || s[i] == '-'))
                        num += s[i++];
                    try { r.id = std::stoi(num); } catch (...) {}
                }
                else if (key == "process" || key == "gesture" || key == "action")
                {
                    std::string v = ParseJsonString(s, i);
                    if (key == "process") r.process = v;
                    else if (key == "gesture") r.gesture = v;
                    else r.action = v;
                }
                else if (key == "enabled")
                {
                    if (i + 4 <= s.size() && s.compare(i, 4, "true") == 0) { r.enabled = true; i += 4; }
                    else if (i + 5 <= s.size() && s.compare(i, 5, "false") == 0) { r.enabled = false; i += 5; }
                    else SkipJsonValue(s, i);
                }
                else
                {
                    SkipJsonValue(s, i);
                }
                SkipJsonWs(s, i);
                if (i < s.size() && s[i] == ',') { ++i; continue; }
                if (i < s.size() && s[i] == '}') { ++i; break; }
            }
            out.push_back(r);
            SkipJsonWs(s, i);
            if (i < s.size() && s[i] == ',') { ++i; continue; }
            if (i < s.size() && s[i] == ']') { ++i; return out; }
        }
        return out;
    }

    // 解析字符串数组：["a.exe", "b.exe"]
    std::vector<std::string> ParseStringArray(const std::string &s, size_t &i)
    {
        std::vector<std::string> out;
        SkipJsonWs(s, i);
        if (i >= s.size() || s[i] != '[') return out;
        ++i;
        while (true)
        {
            SkipJsonWs(s, i);
            if (i < s.size() && s[i] == ']') { ++i; return out; }
            std::string v = ParseJsonString(s, i);
            if (!v.empty()) out.push_back(v);
            SkipJsonWs(s, i);
            if (i < s.size() && s[i] == ',') { ++i; continue; }
            if (i < s.size() && s[i] == ']') { ++i; return out; }
            return out;
        }
    }

    // Skip an arbitrary JSON value (used for unknown top-level keys).
    void SkipJsonValue(const std::string &s, size_t &i)
    {
        SkipJsonWs(s, i);
        int depth = 0;
        bool inStr = false;
        bool esc = false;
        while (i < s.size())
        {
            char c = s[i];
            if (esc) { esc = false; ++i; continue; }
            if (c == '\\') { esc = true; ++i; continue; }
            if (c == '"') { inStr = !inStr; ++i; continue; }
            if (!inStr)
            {
                if (c == '{' || c == '[') { ++depth; }
                else if (c == '}' || c == ']')
                {
                    if (depth == 0) return;
                    --depth;
                }
                else if (c == ',' && depth == 0)
                {
                    return;
                }
            }
            ++i;
        }
    }

    SettingsJson ParseSettings(const std::string &json)
    {
        SettingsJson s;
        size_t i = 0;
        SkipJsonWs(json, i);
        if (i >= json.size() || json[i] != '{') return s;
        ++i;
        while (true)
        {
            SkipJsonWs(json, i);
            if (i < json.size() && json[i] == '}') break;
            std::string key = ParseJsonString(json, i);
            SkipJsonWs(json, i);
            if (i >= json.size() || json[i] != ':') break;
            ++i;
            if (key == "basic")
            {
                ParseJsonStringObject(json, i, s.basic);
            }
            else if (key == "lalt")
            {
                ParseJsonStringObject(json, i, s.lalt);
            }
            else if (key == "edge")
            {
                ParseJsonStringObject(json, i, s.edge);
            }
            else if (key == "gesture")
            {
                ParseJsonStringObject(json, i, s.gesture);
            }
            else if (key == "gestures")
            {
                s.gestures = ParseGestures(json, i);
            }
            else if (key == "appRules")
            {
                s.appRules = ParseAppRules(json, i);
            }
            else if (key == "blocklist")
            {
                s.blocklist = ParseStringArray(json, i);
            }
            else
            {
                SkipJsonValue(json, i);
            }
            SkipJsonWs(json, i);
            if (i < json.size() && json[i] == ',') { ++i; continue; }
            if (i < json.size() && json[i] == '}') break;
        }
        return s;
    }

    // ---------------------------------------------------------------------------
    // Settings file I/O
    // ---------------------------------------------------------------------------
    SettingsJson g_settings;
    std::mutex g_settingsMutex;

    // 边缘动作默认值：左边缘音量，右边缘亮度，宽度 5px
    const std::unordered_map<std::string, std::string> kDefaultEdge = {
        {"left", "volume"},
        {"right", "brightness"},
        {"width", "5"},
    };

    // 手势视觉默认值：轨迹颜色 #008cff（与原硬编码 RGB(0,140,255) 一致），
    // 识别成功颜色 #06b6d4，线条粗细 4px
    const std::unordered_map<std::string, std::string> kDefaultGesture = {
        {"trailColor", "#008cff"},
        {"successColor", "#06b6d4"},
        {"lineWidth", "4"},
    };

    // 手势规则默认值（8 方向，与原硬编码行为一致）
    const std::vector<GestureRule> kDefaultGestures = {
        {1,  "上",   "copy",          true},
        {2,  "下",   "paste",         true},
        {3,  "左",   "back",          true},
        {4,  "右",   "forward",       true},
        {5,  "右下", "close",         true},
        {6,  "左下", "close_similar", true},
        {7,  "右上", "maximize",      true},
        {8,  "左上", "esc",           true},
    };

    void LoadSettingsFile()
    {
        std::lock_guard<std::mutex> lock(g_settingsMutex);
        auto path = GetSettingsPath();
        std::string content = ReadFileAsString(path);
        if (content.empty())
        {
            g_settings.basic = kDefaultBasic;
            g_settings.lalt = kDefaultLAlt;
            g_settings.edge = kDefaultEdge;
            g_settings.gesture = kDefaultGesture;
            g_settings.gestures = kDefaultGestures;
        }
        else
        {
            g_settings = ParseSettings(content);
            if (g_settings.basic.empty())
                g_settings.basic = kDefaultBasic;
            if (g_settings.lalt.empty())
                g_settings.lalt = kDefaultLAlt;
            if (g_settings.edge.empty())
                g_settings.edge = kDefaultEdge;
            if (g_settings.gesture.empty())
                g_settings.gesture = kDefaultGesture;
            if (g_settings.gestures.empty())
                g_settings.gestures = kDefaultGestures;
        }
        // Build action maps from loaded settings under the action mutex
        {
            std::lock_guard<std::mutex> actionLock(g_actionMutex);
            BuildActionFromConfig(g_settings.basic, g_basicActions);
            BuildActionFromConfig(g_settings.lalt, g_laltActions);
        }
    }

    // 读取边缘动作类型（线程安全快照）
    std::string GetEdgeAction(const std::string &side)
    {
        std::lock_guard<std::mutex> lock(g_settingsMutex);
        auto it = g_settings.edge.find(side);
        if (it != g_settings.edge.end())
            return it->second;
        auto def = kDefaultEdge.find(side);
        return def != kDefaultEdge.end() ? def->second : "";
    }

    int GetEdgeWidth()
    {
        std::lock_guard<std::mutex> lock(g_settingsMutex);
        auto it = g_settings.edge.find("width");
        if (it == g_settings.edge.end())
            return 5;
        try { return std::max(1, std::stoi(it->second)); }
        catch (...) { return 5; }
    }

    // 解析 "#RRGGBB" 为 RGB 三分量。失败时返回 false，保持输出参数不变。
    bool ParseHexColor(const std::string &hex, BYTE &r, BYTE &g, BYTE &b)
    {
        if (hex.size() != 7 || hex[0] != '#')
            return false;
        auto hexVal = [](char c) -> int {
            if (c >= '0' && c <= '9') return c - '0';
            if (c >= 'a' && c <= 'f') return c - 'a' + 10;
            if (c >= 'A' && c <= 'F') return c - 'A' + 10;
            return -1;
        };
        int r1 = hexVal(hex[1]), r2 = hexVal(hex[2]);
        int g1 = hexVal(hex[3]), g2 = hexVal(hex[4]);
        int b1 = hexVal(hex[5]), b2 = hexVal(hex[6]);
        if (r1 < 0 || r2 < 0 || g1 < 0 || g2 < 0 || b1 < 0 || b2 < 0)
            return false;
        r = (BYTE)((r1 << 4) | r2);
        g = (BYTE)((g1 << 4) | g2);
        b = (BYTE)((b1 << 4) | b2);
        return true;
    }

    // 手势视觉配置快照（线程安全）
    struct GestureVisual
    {
        BYTE r = 0, g = 140, b = 255;       // 轨迹颜色，默认 RGB(0,140,255)
        BYTE sr = 6, sg = 182, sb = 212;    // 识别成功颜色，默认 RGB(6,182,212) #06b6d4
        int width = 4;                       // 默认 4px
    };

    GestureVisual GetGestureVisual()
    {
        std::lock_guard<std::mutex> lock(g_settingsMutex);
        GestureVisual v;
        auto it = g_settings.gesture.find("trailColor");
        if (it != g_settings.gesture.end())
            ParseHexColor(it->second, v.r, v.g, v.b);
        auto itS = g_settings.gesture.find("successColor");
        if (itS != g_settings.gesture.end())
            ParseHexColor(itS->second, v.sr, v.sg, v.sb);
        auto itW = g_settings.gesture.find("lineWidth");
        if (itW != g_settings.gesture.end())
        {
            try { v.width = std::max(1, std::min(20, std::stoi(itW->second))); }
            catch (...) {}
        }
        return v;
    }

    // 获取前台窗口对应的进程名（小写，含 .exe 后缀）。
    // 使用 QueryFullProcessImageNameW（Vista+），无需 psapi 链接。
    std::string GetForegroundProcessName()
    {
        HWND hwnd = GetForegroundWindow();
        if (!hwnd)
            return {};
        DWORD pid = 0;
        GetWindowThreadProcessId(hwnd, &pid);
        if (!pid)
            return {};
        HANDLE hProc = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
        if (!hProc)
            return {};
        wchar_t path[MAX_PATH] = {0};
        DWORD size = MAX_PATH;
        BOOL ok = QueryFullProcessImageNameW(hProc, 0, path, &size);
        CloseHandle(hProc);
        if (!ok || size == 0)
            return {};
        std::wstring wpath(path);
        size_t slash = wpath.find_last_of(L"\\/");
        if (slash != std::wstring::npos)
            wpath = wpath.substr(slash + 1);
        // 用 WideCharToMultiByte 转窄串（CP_ACP：与系统区域匹配，兼容非 ASCII 进程名）
        int needed = WideCharToMultiByte(CP_ACP, 0, wpath.c_str(), (int)wpath.size(),
                                         nullptr, 0, nullptr, nullptr);
        std::string name;
        if (needed > 0) {
            name.resize(needed);
            WideCharToMultiByte(CP_ACP, 0, wpath.c_str(), (int)wpath.size(),
                                &name[0], needed, nullptr, nullptr);
        }
        // 转小写
        for (auto &c : name)
            c = (char)tolower((unsigned char)c);
        return name;
    }

    // 判断当前前台进程是否在屏蔽列表中
    bool IsForegroundBlocked(const std::string &proc)
    {
        if (proc.empty())
            return false;
        std::vector<std::string> snapshot;
        {
            std::lock_guard<std::mutex> lock(g_settingsMutex);
            snapshot = g_settings.blocklist;
        }
        for (const auto &b : snapshot)
        {
            if (_stricmp(b.c_str(), proc.c_str()) == 0)
                return true;
        }
        return false;
    }

    // 按方向查找应用规则（命中返回 action id；未命中返回空串）
    std::string FindAppRuleAction(const std::string &direction, const std::string &process)
    {
        if (direction.empty() || process.empty())
            return {};
        std::vector<AppRule> snapshot;
        {
            std::lock_guard<std::mutex> lock(g_settingsMutex);
            snapshot = g_settings.appRules;
        }
        for (const auto &r : snapshot)
        {
            if (r.enabled && r.gesture == direction &&
                _stricmp(r.process.c_str(), process.c_str()) == 0)
            {
                return r.action;
            }
        }
        return {};
    }

    // ---------------------------------------------------------------------------
    // 手势规则查表 + 执行
    // ---------------------------------------------------------------------------

    // 前向声明：实际定义在 1800+ 行的"键盘快捷键发送"段
    void SendCopy();
    void SendPaste();
    void SendCut();
    void SendBack();
    void SendForward();
    void SendClose();
    void SendEsc();
    void MinimizeForeground();
    void MaximizeToggleForeground();
    void CloseSimilarWindows();

    // 根据 dx/dy 识别 8 方向，返回 "上"/"下"/"左"/"右"/"左上"/"右上"/"左下"/"右下" 或空字符串
    // 阈值与原硬编码逻辑一致：正交方向要求主轴位移 > 50 且副轴 < 主轴/2；
    // 对角线要求两轴都 > 50 且比值在 [1/3, 3] 区间。
    std::string DetectGestureDirection(int dx, int dy)
    {
        int adx = abs(dx), ady = abs(dy);
        if (adx < 50 && ady < 50)
            return "";

        // 正交方向
        if (ady < adx / 2 && adx >= 50)
            return dx < 0 ? "左" : "右";
        if (adx < ady / 2 && ady >= 50)
            return dy < 0 ? "上" : "下";

        // 对角线方向（两轴都足够大且比值接近）
        if (adx >= 50 && ady >= 50 && adx > ady / 3 && ady > adx / 3)
        {
            // Windows 屏幕坐标：y 向下为正
            // dy<0 = 向上, dx<0 = 向左
            bool up = dy < 0;
            bool left = dx < 0;
            if (up && left)      return "左上";
            if (up && !left)     return "右上";
            if (!up && left)     return "左下";
            return "右下";
        }
        return "";
    }

    // 执行 action id 对应的函数
    void ExecuteGestureAction(const std::string &action)
    {
        if (action == "copy")               SendCopy();
        else if (action == "paste")         SendPaste();
        else if (action == "cut")           SendCut();
        else if (action == "back")          SendBack();
        else if (action == "forward")       SendForward();
        else if (action == "close")         SendClose();
        else if (action == "close_similar") CloseSimilarWindows();
        else if (action == "minimize")      MinimizeForeground();
        else if (action == "maximize")      MaximizeToggleForeground();
        else if (action == "esc")           SendEsc();
        // 未知 action：什么都不做
    }

    // 按方向查找启用的手势规则并执行。返回是否命中。
    // 查找优先级：应用规则（按前台进程匹配） > 全局规则
    // proc 参数复用 WM_RBUTTONDOWN 时缓存的进程名，避免一次手势调两次 GetForegroundProcessName
    bool FindAndExecuteGesture(const std::string &direction, const std::string &proc)
    {
        if (direction.empty())
            return false;

        // 1. 优先查应用规则
        if (!proc.empty())
        {
            std::string appAction = FindAppRuleAction(direction, proc);
            if (!appAction.empty())
            {
                // G2: 应用规则 action 为 do_nothing 时，不吞掉右键，让原生菜单出现
                if (appAction == "do_nothing")
                    return false;
                ExecuteGestureAction(appAction);
                return true;
            }
        }

        // 2. 回退到全局规则
        std::vector<GestureRule> snapshot;
        {
            std::lock_guard<std::mutex> lock(g_settingsMutex);
            snapshot = g_settings.gestures;
        }
        for (const auto &r : snapshot)
        {
            if (r.enabled && r.gesture == direction)
            {
                ExecuteGestureAction(r.action);
                return true;
            }
        }
        return false;
    }

    // ---------------------------------------------------------------------------
    // Launch CapSetting.exe
    // ---------------------------------------------------------------------------
    void OpenSettingsPage()
    {
        wchar_t exePath[MAX_PATH];
        GetModuleFileNameW(nullptr, exePath, MAX_PATH);
        std::wstring dir(exePath);
        dir = dir.substr(0, dir.find_last_of(L"\\/") + 1);
        std::wstring settingPath = dir + L"CapSetting.exe";

        ShellExecuteW(nullptr, L"open", settingPath.c_str(), nullptr, dir.c_str(), SW_SHOW);
    }

    // ---------------------------------------------------------------------------
    // CapsLock toggle - uses stack array to avoid heap allocation
    // ---------------------------------------------------------------------------
    void ToggleCapsLock()
    {
        INPUT inputs[2] = {};
        inputs[0].type = INPUT_KEYBOARD;
        inputs[0].ki.wVk = VK_CAPITAL;
        inputs[1].type = INPUT_KEYBOARD;
        inputs[1].ki.wVk = VK_CAPITAL;
        inputs[1].ki.dwFlags = KEYEVENTF_KEYUP;
        SendInput(2, inputs, sizeof(INPUT));
    }

    // Thread-local INPUT buffer - reused across hook callbacks to avoid
    // heap allocation on every triggered action.
    thread_local std::vector<INPUT> tls_inputBuf;

    // Return true for modifier keys that have no bound action. Passing these
    // through avoids breaking system shortcuts (e.g. Caps+Ctrl+C) when the
    // modifier itself is not configured as a CapsLock+ trigger.
    bool IsUnboundModifier(WORD vk)
    {
        switch (vk)
        {
        case VK_LCONTROL:
        case VK_RCONTROL:
        case VK_CONTROL:
        case VK_LSHIFT:
        case VK_RSHIFT:
        case VK_SHIFT:
        case VK_LMENU:
        case VK_RMENU:
        case VK_MENU:
        case VK_LWIN:
        case VK_RWIN:
            return true;
        default:
            return false;
        }
    }

    // ---------------------------------------------------------------------------
    // Low-level keyboard hook
    // ---------------------------------------------------------------------------
    LRESULT CALLBACK LowLevelKeyboardProc(int nCode, WPARAM wParam, LPARAM lParam)
    {
        if (nCode < 0)
        {
            return CallNextHookEx(g_hHook, nCode, wParam, lParam);
        }

        auto *pKbd = reinterpret_cast<KBDLLHOOKSTRUCT *>(lParam);

        // Skip injected events to avoid re-entrancy from SendInput
        if (pKbd->flags & (LLKHF_INJECTED | LLKHF_LOWER_IL_INJECTED))
        {
            return CallNextHookEx(g_hHook, nCode, wParam, lParam);
        }

        const bool down = (wParam == WM_KEYDOWN || wParam == WM_SYSKEYDOWN);
        const WORD vk = static_cast<WORD>(pKbd->vkCode);

        // ── CapsLock key handling ──
        if (vk == VK_CAPITAL)
        {
            if (down)
            {
                if (!g_capsDown)
                {
                    g_capsDown = true;
                    g_capsUsed = false;
                    g_laltDown = (GetAsyncKeyState(VK_LMENU) & 0x8000) != 0;
                    g_capsDownTick = GetTickCount();
                }
                return 1;
            }
            // CapsLock up
            g_capsDown = false;
            g_laltDown = false;
            if (!g_capsUsed)
            {
                DWORD elapsed = GetTickCount() - g_capsDownTick;
                if (elapsed < 300)
                {
                    ToggleCapsLock();
                }
            }
            return 1;
        }

        // ── Pass through if CapsLock not held ──
        if (!g_capsDown)
        {
            return CallNextHookEx(g_hHook, nCode, wParam, lParam);
        }

        // ── CapsLock is held: consume all keystrokes ──
        if (down)
        {
            if (vk == VK_LMENU)
            {
                g_laltDown = true;
                return 1;
            }

            std::lock_guard<std::mutex> lock(g_actionMutex);
            const auto &map = g_laltDown ? g_laltActions : g_basicActions;
            const auto it = map.find(vk);
            if (it != map.end())
            {
                g_capsUsed = true;

                // Release the original key (avoid stuck key)
                tls_inputBuf.clear();
                PushKey(tls_inputBuf, vk, true);
                FlushInput(tls_inputBuf);

                // Execute the action
                it->second(tls_inputBuf);
                FlushInput(tls_inputBuf);
            }
            else if (IsUnboundModifier(vk))
            {
                // Modifier with no binding: pass it through so system shortcuts
                // like Caps+Ctrl+C still work.
                return CallNextHookEx(g_hHook, nCode, wParam, lParam);
            }
            return 1;
        }

        // Key up while CapsLock held
        if (vk == VK_LMENU)
        {
            g_laltDown = false;
        }
        return 1;
    }

    // ---------------------------------------------------------------------------
    // Forward declarations for mouse gesture (defined after HookThreadProc)
    // ---------------------------------------------------------------------------
    LRESULT CALLBACK LowLevelMouseProc(int nCode, WPARAM wParam, LPARAM lParam);
    void InitOverlay();
    void DestroyOverlay();

    HHOOK g_mouseHook = nullptr;
    DWORD g_hookThreadId = 0; // for PostThreadMessageW deferred actions

    // ---------------------------------------------------------------------------
    // Dedicated hook thread message loop
    // Uses MsgWaitForMultipleObjects + exit event instead of PostThreadMessageW
    // to reliably wake the thread on exit.
    // ---------------------------------------------------------------------------
    void HookThreadProc()
    {
        g_hookThreadId = GetCurrentThreadId();

        g_hHook = SetWindowsHookExW(WH_KEYBOARD_LL, LowLevelKeyboardProc,
                                    g_hHookInstance, 0);
        if (!g_hHook)
            return;

        // Install mouse gesture hook and overlay
        g_mouseHook = SetWindowsHookExW(WH_MOUSE_LL, LowLevelMouseProc,
                                        g_hHookInstance, 0);
        InitOverlay();

        g_hookRunning = true;

        MSG msg;
        while (g_hookRunning)
        {
            DWORD result = MsgWaitForMultipleObjects(1, &g_hookExitEvent, FALSE,
                                                     INFINITE, QS_ALLINPUT);
            if (result == WAIT_OBJECT_0)
            {
                // Exit event signaled
                break;
            }
            // Drain all pending messages
            while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE))
            {
                if (msg.message == WM_SIMULATE_RCLICK)
                {
                    // Deferred right-click simulation (outside hook callback)
                    INPUT inputs[2] = {};
                    inputs[0].type = INPUT_MOUSE;
                    inputs[0].mi.dwFlags = MOUSEEVENTF_RIGHTDOWN;
                    inputs[1].type = INPUT_MOUSE;
                    inputs[1].mi.dwFlags = MOUSEEVENTF_RIGHTUP;
                    SendInput(2, inputs, sizeof(INPUT));
                }
                else
                {
                    TranslateMessage(&msg);
                    DispatchMessageW(&msg);
                }
            }
        }

        // Cleanup mouse hook and overlay
        if (g_mouseHook)
        {
            UnhookWindowsHookEx(g_mouseHook);
            g_mouseHook = nullptr;
        }
        DestroyOverlay();

        if (g_hHook)
        {
            UnhookWindowsHookEx(g_hHook);
            g_hHook = nullptr;
        }
    }

    void StartHookThread()
    {
        if (g_hookRunning)
            return;
        g_hookExitEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        g_hookThread = std::thread(HookThreadProc);
    }

    void StopHookThread()
    {
        if (!g_hookRunning)
            return;
        g_hookRunning = false;
        if (g_hookExitEvent)
        {
            SetEvent(g_hookExitEvent);
        }
        if (g_hookThread.joinable())
        {
            g_hookThread.join();
        }
        if (g_hookExitEvent)
        {
            CloseHandle(g_hookExitEvent);
            g_hookExitEvent = nullptr;
        }
    }

    // ---------------------------------------------------------------------------
    // Mouse gesture: right-click + drag left = Back (Alt+Left)
    // ---------------------------------------------------------------------------

    // Gesture state
    bool g_rbuttonDown = false;
    bool g_gestureBlocked = false;  // 当前前台进程在 blocklist 中，禁用手势
    std::string g_gestureProcessName;  // WM_RBUTTONDOWN 时缓存的前台进程名，BUTTONUP 时复用，避免一次手势调两次 GetForegroundProcessName
    bool g_gestureActive = false;
    POINT g_gestureStart = {0, 0};
    POINT g_gestureLast = {0, 0};

    // Rectangle gesture tracking for screenshot
    std::vector<POINT> g_gesturePoints;
    constexpr int kMinGesturePoints = 20; // 最少需要20个点才认为是画矩形

    // Transparent overlay window for drawing the blue trail
    // Only covers the work area (excludes taskbar) to avoid hiding the taskbar.
    HWND g_overlayWnd = nullptr;
    const wchar_t kOverlayClass[] = L"CapsCursorOverlay";
    HBITMAP g_overlayBmp = nullptr;
    HBITMAP g_overlayOldBmp = nullptr; // original stock bitmap, restored before cleanup
    void *g_overlayBits = nullptr;
    HDC g_overlayDC = nullptr;
    int g_workX = 0, g_workY = 0;
    int g_workW = 0, g_workH = 0;

    // Draw a thick line with per-pixel alpha into the 32-bit bitmap.
    // width 控制线条粗细（像素），按 width×width 方块绘制每个采样点。
    void DrawAlphaLine(int x1, int y1, int x2, int y2, BYTE r, BYTE g, BYTE b, BYTE a, int width)
    {
        if (!g_overlayBits)
            return;
        if (width < 1)
            width = 1;
        int dx = abs(x2 - x1), dy = abs(y2 - y1);
        int sx = x1 < x2 ? 1 : -1, sy = y1 < y2 ? 1 : -1;
        int err = dx - dy;
        BYTE *bits = (BYTE *)g_overlayBits;
        int stride = g_workW * 4;
        int half = width / 2;
        int upper = (width - 1) / 2; // 偶数宽度时上界比下界小 1，保证方块总像素数 = width*width

        auto setPixel = [&](int px, int py)
        {
            if ((unsigned)px < (unsigned)g_workW && (unsigned)py < (unsigned)g_workH)
            {
                BYTE *p = bits + py * stride + px * 4;
                if (p[3] < a)
                {
                    p[0] = b;
                    p[1] = g;
                    p[2] = r;
                    p[3] = a;
                }
            }
        };

        while (true)
        {
            // 以 (x1, y1) 为中心绘制 width×width 方块
            for (int oy = -half; oy <= upper; ++oy)
                for (int ox = -half; ox <= upper; ++ox)
                    setPixel(x1 + ox, y1 + oy);
            if (x1 == x2 && y1 == y2)
                break;
            int e2 = 2 * err;
            if (e2 > -dy)
            {
                err -= dy;
                x1 += sx;
            }
            if (e2 < dx)
            {
                err += dx;
                y1 += sy;
            }
        }
    }

    void UpdateOverlay()
    {
        if (!g_overlayWnd || !g_overlayBmp)
            return;
        HDC hdc = GetDC(nullptr);
        POINT ptSrc = {0, 0};
        POINT ptDst = {g_workX, g_workY};
        SIZE sizeWnd = {g_workW, g_workH};
        BLENDFUNCTION blend = {AC_SRC_OVER, 0, 255, AC_SRC_ALPHA};
        UpdateLayeredWindow(g_overlayWnd, hdc, &ptDst, &sizeWnd,
                            g_overlayDC, &ptSrc, 0, &blend, ULW_ALPHA);
        ReleaseDC(nullptr, hdc);
    }

    void ShowOverlay()
    {
        if (g_overlayWnd)
        {
            SetWindowPos(g_overlayWnd, HWND_TOPMOST,
                         g_workX, g_workY, g_workW, g_workH,
                         SWP_NOACTIVATE | SWP_SHOWWINDOW);
        }
    }

    void HideOverlay()
    {
        if (g_overlayWnd)
            ShowWindow(g_overlayWnd, SW_HIDE);
        if (g_overlayBits)
            memset(g_overlayBits, 0, (size_t)g_workW * g_workH * 4);
    }

    void InitOverlay()
    {
        RECT workArea;
        SystemParametersInfoW(SPI_GETWORKAREA, 0, &workArea, 0);
        g_workX = workArea.left;
        g_workY = workArea.top;
        g_workW = workArea.right - workArea.left;
        g_workH = workArea.bottom - workArea.top;

        HDC hdcScreen = GetDC(nullptr);

        WNDCLASSEXW wc = {};
        wc.cbSize = sizeof(WNDCLASSEXW);
        wc.lpfnWndProc = DefWindowProcW;
        wc.hInstance = g_hHookInstance;
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.lpszClassName = kOverlayClass;
        RegisterClassExW(&wc);

        g_overlayWnd = CreateWindowExW(
            WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_TOPMOST | WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW,
            kOverlayClass, L"", WS_POPUP,
            g_workX, g_workY, g_workW, g_workH,
            nullptr, nullptr, g_hHookInstance, nullptr);

        // 32-bit ARGB DIB section
        BITMAPINFO bmi = {};
        bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        bmi.bmiHeader.biWidth = g_workW;
        bmi.bmiHeader.biHeight = -g_workH; // top-down
        bmi.bmiHeader.biPlanes = 1;
        bmi.bmiHeader.biBitCount = 32;
        bmi.bmiHeader.biCompression = BI_RGB;

        g_overlayBmp = CreateDIBSection(hdcScreen, &bmi, DIB_RGB_COLORS, &g_overlayBits, nullptr, 0);
        ReleaseDC(nullptr, hdcScreen);

        g_overlayDC = CreateCompatibleDC(nullptr);
        g_overlayOldBmp = (HBITMAP)SelectObject(g_overlayDC, g_overlayBmp);
    }

    void DestroyOverlay()
    {
        if (g_overlayDC && g_overlayOldBmp)
        {
            SelectObject(g_overlayDC, g_overlayOldBmp);
            g_overlayOldBmp = nullptr;
        }
        if (g_overlayDC)
        {
            DeleteDC(g_overlayDC);
            g_overlayDC = nullptr;
        }
        if (g_overlayBmp)
        {
            DeleteObject(g_overlayBmp);
            g_overlayBmp = nullptr;
        }
        g_overlayBits = nullptr;
        if (g_overlayWnd)
        {
            DestroyWindow(g_overlayWnd);
            g_overlayWnd = nullptr;
        }
    }

    // ---------------------------------------------------------------------------
    // Rectangle screenshot: capture a region and show it as a topmost window
    // ---------------------------------------------------------------------------
    const wchar_t kScreenshotClass[] = L"CapsCursorScreenshot";
    const int kScreenshotShadow = 10; // 四周阴影宽度

    // Per-window GDI data stored via GWLP_USERDATA so each screenshot window
    // owns and frees its own resources (supports multiple simultaneous windows).
    struct ScreenshotData
    {
        HBITMAP bmp;        // 显示用 DIB（随 zoom 重建）
        HDC dc;
        HBITMAP oldBmp;     // original stock bitmap, must be restored before deleting dc/bmp
        BYTE *dibBits;      // 显示 DIB 像素指针（CreateDIBSection 返回）
        HBITMAP rawBmp;     // 原始截图 DIB（固定尺寸 rawW × rawH，HALFTONE 缩放源）
        HDC rawDC;          // 原始截图内存 DC
        HBITMAP rawOldBmp;
        int rawW, rawH;     // 原始截图尺寸
        int dibW, dibH;     // 当前 DIB 尺寸
        RECT cropRect;      // 当前裁剪区域（相对于 rawBmp 坐标）
        double zoom;        // 显示缩放倍数
        int dragMode;       // 0=无, 1=左 2=右 4=上 8=下
        POINT dragStart;    // 拖拽起点（屏幕坐标）
        RECT dragStartCrop; // 拖拽起始 cropRect
        bool moving;        // 是否在移动窗口
        POINT moveStart;    // 移动起点
        int baseX, baseY;   // DIB 左上角屏幕坐标 = baseX + cropRect.left
    };
    std::atomic<int> g_screenshotCount{0}; // tracks live screenshot windows for hook bypass

    // 重新生成截图窗口的显示内容：StretchBlt(HALFTONE) 缩放 + 修正 alpha + 生成阴影
    void RegenerateScreenshotDisplay(HWND hwnd, ScreenshotData *sd)
    {
        int cropW = sd->cropRect.right - sd->cropRect.left;
        int cropH = sd->cropRect.bottom - sd->cropRect.top;
        int dispW = (int)(cropW * sd->zoom);
        int dispH = (int)(cropH * sd->zoom);
        int totalW = dispW + kScreenshotShadow * 2;
        int totalH = dispH + kScreenshotShadow * 2;

        // DIB 尺寸变化时重建
        if (sd->dibW != totalW || sd->dibH != totalH)
        {
            if (sd->dc && sd->oldBmp)
                SelectObject(sd->dc, sd->oldBmp);
            if (sd->bmp)
                DeleteObject(sd->bmp);

            BITMAPV5HEADER bv5 = {};
            bv5.bV5Size = sizeof(BITMAPV5HEADER);
            bv5.bV5Width = totalW;
            bv5.bV5Height = -totalH;
            bv5.bV5Planes = 1;
            bv5.bV5BitCount = 32;
            bv5.bV5Compression = BI_RGB;
            bv5.bV5AlphaMask = 0xFF000000;
            bv5.bV5RedMask = 0x00FF0000;
            bv5.bV5GreenMask = 0x0000FF00;
            bv5.bV5BlueMask = 0x000000FF;

            BYTE *newBits = nullptr;
            HDC hdcScreen = GetDC(NULL);
            HBITMAP newBmp = CreateDIBSection(hdcScreen, (BITMAPINFO *)&bv5, DIB_RGB_COLORS, (void **)&newBits, NULL, 0);
            ReleaseDC(NULL, hdcScreen);

            if (!newBmp || !newBits)
                return;

            sd->bmp = newBmp;
            sd->dibBits = newBits;
            sd->dibW = totalW;
            sd->dibH = totalH;
            sd->oldBmp = (HBITMAP)SelectObject(sd->dc, newBmp);
        }

        // 1. 用 StretchBlt + HALFTONE 高质量缩放截图内容
        SetStretchBltMode(sd->dc, HALFTONE);
        StretchBlt(sd->dc, kScreenshotShadow, kScreenshotShadow, dispW, dispH,
                   sd->rawDC, sd->cropRect.left, sd->cropRect.top, cropW, cropH, SRCCOPY);

        // 2. 修正截图区域 alpha=255（StretchBlt 到 32位 DIB 时 alpha 可能为 0）+ 填充阴影
        const int maxAlpha = 80;
        for (int y = 0; y < totalH; y++)
        {
            BYTE *row = sd->dibBits + (size_t)y * totalW * 4;
            int imgY = y - kScreenshotShadow;
            for (int x = 0; x < totalW; x++)
            {
                int imgX = x - kScreenshotShadow;
                if (imgX >= 0 && imgX < dispW && imgY >= 0 && imgY < dispH)
                {
                    row[x * 4 + 3] = 255;  // 强制 alpha=255
                }
                else
                {
                    int dx = 0, dy = 0;
                    if (imgX < 0) dx = -imgX;
                    else if (imgX >= dispW) dx = imgX - dispW + 1;
                    if (imgY < 0) dy = -imgY;
                    else if (imgY >= dispH) dy = imgY - dispH + 1;
                    double dist = std::sqrt((double)(dx * dx + dy * dy));
                    double t = std::min(dist / kScreenshotShadow, 1.0);
                    double alpha = (1.0 - t) * (1.0 - t) * maxAlpha;
                    row[x * 4 + 0] = 0;
                    row[x * 4 + 1] = 0;
                    row[x * 4 + 2] = 0;
                    row[x * 4 + 3] = (BYTE)alpha;
                }
            }
        }

        BLENDFUNCTION blend = {};
        blend.BlendOp = AC_SRC_OVER;
        blend.SourceConstantAlpha = 255;
        blend.AlphaFormat = AC_SRC_ALPHA;
        SIZE size = {totalW, totalH};
        POINT ptSrc = {0, 0};
        POINT ptDst = {sd->baseX + sd->cropRect.left, sd->baseY + sd->cropRect.top};
        UpdateLayeredWindow(hwnd, NULL, &ptDst, &size, sd->dc, &ptSrc, 0, &blend, ULW_ALPHA);
    }

    // 仅更新分层窗口位置（移动时用，不重填像素）
    void UpdateScreenshotPosition(HWND hwnd, ScreenshotData *sd)
    {
        BLENDFUNCTION blend = {};
        blend.BlendOp = AC_SRC_OVER;
        blend.SourceConstantAlpha = 255;
        blend.AlphaFormat = AC_SRC_ALPHA;
        SIZE size = {sd->dibW, sd->dibH};
        POINT ptSrc = {0, 0};
        POINT ptDst = {sd->baseX + sd->cropRect.left, sd->baseY + sd->cropRect.top};
        UpdateLayeredWindow(hwnd, NULL, &ptDst, &size, sd->dc, &ptSrc, 0, &blend, ULW_ALPHA);
    }

    // 边缘命中检测：返回位掩码 1=左 2=右 4=上 8=下，0=内部（基于显示尺寸）
    int HitTestScreenshotEdge(int mx, int my, const RECT &cropRect, double zoom)
    {
        int dispW = (int)((cropRect.right - cropRect.left) * zoom);
        int dispH = (int)((cropRect.bottom - cropRect.top) * zoom);
        int relX = mx - kScreenshotShadow;
        int relY = my - kScreenshotShadow;
        const int b = 8;
        int edge = 0;
        if (relX >= -b && relX <= b) edge |= 1;
        if (relX >= dispW - b && relX <= dispW + b) edge |= 2;
        if (relY >= -b && relY <= b) edge |= 4;
        if (relY >= dispH - b && relY <= dispH + b) edge |= 8;
        return edge;
    }

    HCURSOR GetScreenshotCursor(int edge)
    {
        if (edge == 0) return NULL;
        bool left = edge & 1, right = edge & 2, top = edge & 4, bottom = edge & 8;
        if ((left && top) || (right && bottom)) return LoadCursor(NULL, IDC_SIZENWSE);
        if ((right && top) || (left && bottom)) return LoadCursor(NULL, IDC_SIZENESW);
        if (left || right) return LoadCursor(NULL, IDC_SIZEWE);
        if (top || bottom) return LoadCursor(NULL, IDC_SIZENS);
        return NULL;
    }

    // Simple rectangle detection from gesture points
    // Returns the bounding box of the gesture if it looks like a rectangle
    bool DetectRectangle(const std::vector<POINT> &points, RECT &outRect)
    {
        if (points.size() < kMinGesturePoints)
            return false;

        // Find bounding box
        int minX = points[0].x, maxX = points[0].x;
        int minY = points[0].y, maxY = points[0].y;
        for (const auto &p : points)
        {
            if (p.x < minX)
                minX = p.x;
            if (p.x > maxX)
                maxX = p.x;
            if (p.y < minY)
                minY = p.y;
            if (p.y > maxY)
                maxY = p.y;
        }

        int w = maxX - minX;
        int h = maxY - minY;

        // Must be at least 50x50 pixels
        if (w < 50 || h < 50)
            return false;

        // Check if the gesture covers most of the bounding box perimeter
        // A rectangle gesture should have points near all 4 edges
        int edgeThreshold = std::max(w, h) / 5; // 20% tolerance

        bool hasTop = false, hasBottom = false, hasLeft = false, hasRight = false;
        for (const auto &p : points)
        {
            if (abs(p.y - minY) < edgeThreshold)
                hasTop = true;
            if (abs(p.y - maxY) < edgeThreshold)
                hasBottom = true;
            if (abs(p.x - minX) < edgeThreshold)
                hasLeft = true;
            if (abs(p.x - maxX) < edgeThreshold)
                hasRight = true;
        }

        // Must have points near all 4 edges
        if (!hasTop || !hasBottom || !hasLeft || !hasRight)
            return false;

        // Calculate total gesture path length
        double pathLen = 0.0;
        for (size_t i = 1; i < points.size(); i++)
        {
            double dx = (double)(points[i].x - points[i - 1].x);
            double dy = (double)(points[i].y - points[i - 1].y);
            pathLen += std::sqrt(dx * dx + dy * dy);
        }
        double perimeter = 2.0 * (w + h);
        // A rectangle gesture should trace most of the perimeter;
        // a diagonal swipe only covers ~sqrt(w²+h²) which is < 40% of perimeter
        if (pathLen < perimeter * 0.5)
            return false;

        outRect.left = minX;
        outRect.top = minY;
        outRect.right = maxX;
        outRect.bottom = maxY;
        return true;
    }

    // Capture a screen region and show it as a topmost window with drop shadow
    void ShowScreenshot(RECT rect)
    {
        int w = rect.right - rect.left;
        int h = rect.bottom - rect.top;
        if (w <= 0 || h <= 0)
            return;

        // 1. 创建原始截图 DIB（w × h，作为 HALFTONE 缩放源）
        BITMAPV5HEADER rawHeader = {};
        rawHeader.bV5Size = sizeof(BITMAPV5HEADER);
        rawHeader.bV5Width = w;
        rawHeader.bV5Height = -h;
        rawHeader.bV5Planes = 1;
        rawHeader.bV5BitCount = 32;
        rawHeader.bV5Compression = BI_RGB;
        rawHeader.bV5AlphaMask = 0xFF000000;
        rawHeader.bV5RedMask = 0x00FF0000;
        rawHeader.bV5GreenMask = 0x0000FF00;
        rawHeader.bV5BlueMask = 0x000000FF;

        BYTE *rawBits = nullptr;
        HDC hdcScreen = GetDC(NULL);
        HBITMAP hRawBmp = CreateDIBSection(hdcScreen, (BITMAPINFO *)&rawHeader, DIB_RGB_COLORS, (void **)&rawBits, NULL, 0);
        if (!hRawBmp || !rawBits)
        {
            ReleaseDC(NULL, hdcScreen);
            return;
        }

        // 2. 截屏到 rawBmp
        HDC hRawDC = CreateCompatibleDC(hdcScreen);
        HBITMAP hRawOldBmp = (HBITMAP)SelectObject(hRawDC, hRawBmp);
        BitBlt(hRawDC, 0, 0, w, h, hdcScreen, rect.left, rect.top, SRCCOPY);
        ReleaseDC(NULL, hdcScreen);

        // 3. 创建显示用 DIB（初始 = 原始尺寸 + 阴影）
        int dibW = w + kScreenshotShadow * 2;
        int dibH = h + kScreenshotShadow * 2;

        BITMAPV5HEADER bv5 = {};
        bv5.bV5Size = sizeof(BITMAPV5HEADER);
        bv5.bV5Width = dibW;
        bv5.bV5Height = -dibH;
        bv5.bV5Planes = 1;
        bv5.bV5BitCount = 32;
        bv5.bV5Compression = BI_RGB;
        bv5.bV5AlphaMask = 0xFF000000;
        bv5.bV5RedMask = 0x00FF0000;
        bv5.bV5GreenMask = 0x0000FF00;
        bv5.bV5BlueMask = 0x000000FF;

        BYTE *pBits = nullptr;
        HDC hdcScreen2 = GetDC(NULL);
        HBITMAP hLayeredBmp = CreateDIBSection(hdcScreen2, (BITMAPINFO *)&bv5, DIB_RGB_COLORS, (void **)&pBits, NULL, 0);
        ReleaseDC(NULL, hdcScreen2);

        if (!hLayeredBmp || !pBits)
        {
            SelectObject(hRawDC, hRawOldBmp);
            DeleteDC(hRawDC);
            DeleteObject(hRawBmp);
            return;
        }

        // 4. 创建分层窗口
        HDC hLayeredDC = CreateCompatibleDC(NULL);
        HBITMAP hOldLayeredBmp = (HBITMAP)SelectObject(hLayeredDC, hLayeredBmp);

        WNDCLASSEXW wc = {};
        wc.cbSize = sizeof(WNDCLASSEXW);
        wc.lpfnWndProc = DefWindowProcW;
        wc.hInstance = GetModuleHandle(NULL);
        wc.hCursor = LoadCursor(NULL, IDC_ARROW);
        wc.lpszClassName = kScreenshotClass;
        RegisterClassExW(&wc);

        HWND hWnd = CreateWindowExW(
            WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_LAYERED,
            kScreenshotClass, L"",
            WS_POPUP,
            rect.left - kScreenshotShadow, rect.top - kScreenshotShadow, dibW, dibH,
            NULL, NULL, GetModuleHandle(NULL), NULL);

        if (!hWnd)
        {
            if (hOldLayeredBmp)
                SelectObject(hLayeredDC, hOldLayeredBmp);
            DeleteDC(hLayeredDC);
            DeleteObject(hLayeredBmp);
            SelectObject(hRawDC, hRawOldBmp);
            DeleteDC(hRawDC);
            DeleteObject(hRawBmp);
            return;
        }

        // 5. 初始化截图窗口数据
        auto *data = new ScreenshotData{};
        data->bmp = hLayeredBmp;
        data->dc = hLayeredDC;
        data->oldBmp = hOldLayeredBmp;
        data->dibBits = pBits;
        data->rawBmp = hRawBmp;
        data->rawDC = hRawDC;
        data->rawOldBmp = hRawOldBmp;
        data->rawW = w;
        data->rawH = h;
        data->dibW = dibW;
        data->dibH = dibH;
        data->cropRect = {0, 0, w, h};
        data->zoom = 1.0;
        data->dragMode = 0;
        data->moving = false;
        data->baseX = rect.left - kScreenshotShadow;
        data->baseY = rect.top - kScreenshotShadow;
        SetWindowLongPtrW(hWnd, GWLP_USERDATA, (LONG_PTR)data);
        ++g_screenshotCount;

        // 6. 生成初始显示内容（StretchBlt + 阴影 + UpdateLayeredWindow）
        RegenerateScreenshotDisplay(hWnd, data);

        // 7. 窗口过程子类化：左键拖拽边缘裁剪、左键内部移动、滚轮缩放、右键关闭
        SetWindowLongPtrW(hWnd, GWLP_WNDPROC, (LONG_PTR) + [](HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) -> LRESULT
                          {
        auto* sd = (ScreenshotData*)GetWindowLongPtrW(hwnd, GWLP_USERDATA);

        if (msg == WM_DESTROY) {
            if (sd) {
                if (sd->dc && sd->oldBmp)
                    SelectObject(sd->dc, sd->oldBmp);
                if (sd->dc) DeleteDC(sd->dc);
                if (sd->bmp) DeleteObject(sd->bmp);
                if (sd->rawDC && sd->rawOldBmp)
                    SelectObject(sd->rawDC, sd->rawOldBmp);
                if (sd->rawDC) DeleteDC(sd->rawDC);
                if (sd->rawBmp) DeleteObject(sd->rawBmp);
                delete sd;
                SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
            }
            --g_screenshotCount;
            return 0;
        }

        if (msg == WM_NCHITTEST) {
            return HTCLIENT;  // 全部作为客户区，自己处理鼠标
        }

        if (msg == WM_SETCURSOR) {
            if (sd && LOWORD(lParam) == HTCLIENT) {
                POINT pt;
                GetCursorPos(&pt);
                ScreenToClient(hwnd, &pt);
                int edge = HitTestScreenshotEdge(pt.x, pt.y, sd->cropRect, sd->zoom);
                HCURSOR c = GetScreenshotCursor(edge);
                if (!c) c = LoadCursor(NULL, IDC_SIZEALL);
                SetCursor(c);
                return TRUE;
            }
            return DefWindowProcW(hwnd, msg, wParam, lParam);
        }

        if (msg == WM_LBUTTONDOWN) {
            if (!sd) return 0;
            POINT pt;
            GetCursorPos(&pt);
            POINT clientPt = pt;
            ScreenToClient(hwnd, &clientPt);
            int edge = HitTestScreenshotEdge(clientPt.x, clientPt.y, sd->cropRect, sd->zoom);
            if (edge) {
                sd->dragMode = edge;
                sd->dragStart = pt;
                sd->dragStartCrop = sd->cropRect;
            } else {
                sd->moving = true;
                sd->moveStart = pt;
            }
            SetCapture(hwnd);
            return 0;
        }

        if (msg == WM_MOUSEMOVE) {
            if (!sd) return 0;
            POINT pt;
            GetCursorPos(&pt);
            if (sd->dragMode) {
                int dx = pt.x - sd->dragStart.x;
                int dy = pt.y - sd->dragStart.y;
                // 拖拽位移除以 zoom 转换为 cropRect 坐标
                int cdx = (int)(dx / sd->zoom);
                int cdy = (int)(dy / sd->zoom);
                RECT nc = sd->dragStartCrop;
                const int minSize = 50;
                if (sd->dragMode & 1)  // 左
                    nc.left = std::max(0, std::min((int)nc.left + cdx, (int)nc.right - minSize));
                if (sd->dragMode & 2)  // 右
                    nc.right = std::max((int)nc.left + minSize, std::min((int)nc.right + cdx, sd->rawW));
                if (sd->dragMode & 4)  // 上
                    nc.top = std::max(0, std::min((int)nc.top + cdy, (int)nc.bottom - minSize));
                if (sd->dragMode & 8)  // 下
                    nc.bottom = std::max((int)nc.top + minSize, std::min((int)nc.bottom + cdy, sd->rawH));
                sd->cropRect = nc;
                RegenerateScreenshotDisplay(hwnd, sd);
            } else if (sd->moving) {
                int dx = pt.x - sd->moveStart.x;
                int dy = pt.y - sd->moveStart.y;
                sd->baseX += dx;
                sd->baseY += dy;
                sd->moveStart = pt;
                UpdateScreenshotPosition(hwnd, sd);  // 移动时只更新位置，不重填像素
            }
            return 0;
        }

        if (msg == WM_MOUSEWHEEL) {
            if (!sd) return 0;
            int delta = GET_WHEEL_DELTA_WPARAM(wParam);
            double oldZoom = sd->zoom;
            double factor = delta > 0 ? 1.1 : 1.0 / 1.1;
            double newZoom = std::max(0.2, std::min(oldZoom * factor, 8.0));
            if (std::abs(newZoom - oldZoom) < 0.001) return 0;

            POINT mousePt;
            GetCursorPos(&mousePt);

            // 图片内容左上角屏幕坐标（缩放前）
            int contentLeft = sd->baseX + sd->cropRect.left + kScreenshotShadow;
            int contentTop = sd->baseY + sd->cropRect.top + kScreenshotShadow;

            // 鼠标相对于图片内容左上角的偏移（缩放前）
            double relX = mousePt.x - contentLeft;
            double relY = mousePt.y - contentTop;

            // 缩放后保持鼠标对应图片点不变
            double newRelX = relX * newZoom / oldZoom;
            double newRelY = relY * newZoom / oldZoom;
            int newContentLeft = mousePt.x - (int)newRelX;
            int newContentTop = mousePt.y - (int)newRelY;

            sd->zoom = newZoom;
            sd->baseX = newContentLeft - sd->cropRect.left - kScreenshotShadow;
            sd->baseY = newContentTop - sd->cropRect.top - kScreenshotShadow;

            RegenerateScreenshotDisplay(hwnd, sd);
            return 0;
        }

        if (msg == WM_LBUTTONUP) {
            if (sd) {
                sd->dragMode = 0;
                sd->moving = false;
            }
            ReleaseCapture();
            return 0;
        }

        if (msg == WM_RBUTTONUP) {
            DestroyWindow(hwnd);  // 右键关闭
            return 0;
        }

        return DefWindowProcW(hwnd, msg, wParam, lParam); });

        ShowWindow(hWnd, SW_SHOW);
    }

    // ---------------------------------------------------------------------------
    // Brightness OSD overlay
    // ---------------------------------------------------------------------------
    void ShowBrightnessOSD(int percent)
    {
        std::thread([percent]() {
            WriteLog(L"ShowBrightnessOSD: started, percent=" + std::to_wstring(percent));

            // Win11 compact OSD layout
            const int W = 280;
            const int H = 76;
            const int cornerR = 16;
            const int barX = 68;
            const int barY = 48;
            const int barW = 200;
            const int barH = 5;

            HDC hdcScreen = GetDC(NULL);
            if (!hdcScreen) {
                WriteLog(L"ShowBrightnessOSD: GetDC failed");
                return;
            }

            BITMAPV5HEADER bv5 = {};
            bv5.bV5Size = sizeof(BITMAPV5HEADER);
            bv5.bV5Width = W;
            bv5.bV5Height = -H;
            bv5.bV5Planes = 1;
            bv5.bV5BitCount = 32;
            bv5.bV5Compression = BI_RGB;
            bv5.bV5AlphaMask = 0xFF000000;
            bv5.bV5RedMask = 0x00FF0000;
            bv5.bV5GreenMask = 0x0000FF00;
            bv5.bV5BlueMask = 0x000000FF;

            BYTE* pBits = nullptr;
            HBITMAP hBmp = CreateDIBSection(hdcScreen, (BITMAPINFO*)&bv5, DIB_RGB_COLORS, (void**)&pBits, NULL, 0);
            ReleaseDC(NULL, hdcScreen);
            if (!hBmp || !pBits) {
                WriteLog(L"ShowBrightnessOSD: CreateDIBSection failed");
                return;
            }

            HDC hDC = CreateCompatibleDC(NULL);
            if (!hDC) {
                WriteLog(L"ShowBrightnessOSD: CreateCompatibleDC failed");
                DeleteObject(hBmp);
                return;
            }
            HBITMAP hOldBmp = (HBITMAP)SelectObject(hDC, hBmp);

            // Clear to transparent
            ZeroMemory(pBits, (size_t)W * H * 4);

            auto setPixel = [&](int x, int y, BYTE r, BYTE g, BYTE b, BYTE a) {
                if (x < 0 || x >= W || y < 0 || y >= H) return;
                BYTE* px = pBits + ((size_t)y * W + x) * 4;
                // UpdateLayeredWindow with AC_SRC_ALPHA expects premultiplied alpha
                px[0] = (BYTE)((b * a) / 255);
                px[1] = (BYTE)((g * a) / 255);
                px[2] = (BYTE)((r * a) / 255);
                px[3] = a;
            };

            auto inRoundedRect = [&](int x, int y, int rx, int ry, int rw, int rh, int r) -> bool {
                if (x < rx || x >= rx + rw || y < ry || y >= ry + rh) return false;
                int x0 = x - rx, y0 = y - ry;
                if (x0 < r && y0 < r && (x0 - r) * (x0 - r) + (y0 - r) * (y0 - r) > r * r) return false;
                if (x0 >= rw - r && y0 < r && (x0 - (rw - r - 1)) * (x0 - (rw - r - 1)) + (y0 - r) * (y0 - r) > r * r) return false;
                if (x0 < r && y0 >= rh - r && (x0 - r) * (x0 - r) + (y0 - (rh - r - 1)) * (y0 - (rh - r - 1)) > r * r) return false;
                if (x0 >= rw - r && y0 >= rh - r && (x0 - (rw - r - 1)) * (x0 - (rw - r - 1)) + (y0 - (rh - r - 1)) * (y0 - (rh - r - 1)) > r * r) return false;
                return true;
            };

            // Light/white rounded panel (Win11 light-mode style)
            for (int y = 0; y < H; y++) {
                for (int x = 0; x < W; x++) {
                    if (inRoundedRect(x, y, 0, 0, W, H, cornerR))
                        setPixel(x, y, 255, 255, 255, 245);
                }
            }

            // Subtle bottom shadow (1px) for depth
            for (int x = cornerR; x < W - cornerR; x++)
                setPixel(x, H - 2, 0, 0, 0, 18);

            // Text via GDI (GDI does not set alpha on 32bpp DIBs)
            SetBkMode(hDC, TRANSPARENT);
            SetTextColor(hDC, RGB(31, 31, 31));

            // Try Segoe UI / Segoe UI Variable first, fallback to Microsoft YaHei
            HFONT hFont = CreateFontW(15, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                                      DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                                      DEFAULT_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Segoe UI");
            HFONT hOldFont = (HFONT)SelectObject(hDC, hFont);

            TextOutW(hDC, barX, 15, L"亮度", 2);
            std::wstring pct = std::to_wstring(std::clamp(percent, 0, 100)) + L"%";
            SIZE pctSize{};
            GetTextExtentPoint32W(hDC, pct.c_str(), (int)pct.length(), &pctSize);
            TextOutW(hDC, W - 16 - pctSize.cx, 15, pct.c_str(), (int)pct.length());

            // Sun icon on the left using Unicode "☼" with a larger font
            HFONT hIconFont = CreateFontW(30, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                                          DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                                          DEFAULT_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Segoe UI Symbol");
            HFONT hOldIconFont = (HFONT)SelectObject(hDC, hIconFont);
            TextOutW(hDC, 20, 22, L"\u263C", 1);
            SelectObject(hDC, hOldIconFont);
            DeleteObject(hIconFont);

            SelectObject(hDC, hOldFont);
            DeleteObject(hFont);

            // Progress bar background (light grey track)
            for (int y = barY; y < barY + barH; y++) {
                for (int x = barX; x < barX + barW; x++) {
                    setPixel(x, y, 220, 220, 220, 255);
                }
            }

            // Progress bar fill (Windows 11 accent blue)
            int fillW = barW * std::clamp(percent, 0, 100) / 100;
            for (int y = barY; y < barY + barH; y++) {
                for (int x = barX; x < barX + fillW; x++) {
                    setPixel(x, y, 0xD4, 0x78, 0x00, 255);
                }
            }

            // Fix alpha for text/icon pixels: GDI leaves alpha=0 on drawn glyphs
            for (int y = 0; y < H; y++) {
                for (int x = 0; x < W; x++) {
                    BYTE* px = pBits + ((size_t)y * W + x) * 4;
                    BYTE b = px[0], g = px[1], r = px[2], a = px[3];
                    // GDI-painted pixels have alpha==0 but non-zero color
                    if (a == 0 && (r != 0 || g != 0 || b != 0)) {
                        px[0] = b;
                        px[1] = g;
                        px[2] = r;
                        px[3] = 255;
                    }
                }
            }

            // Window class (register once)
            static std::atomic<bool> classRegistered{false};
            if (!classRegistered.exchange(true)) {
                WNDCLASSEXW wc = {};
                wc.cbSize = sizeof(WNDCLASSEXW);
                wc.lpfnWndProc = DefWindowProcW;
                wc.hInstance = GetModuleHandle(NULL);
                wc.hbrBackground = (HBRUSH)GetStockObject(NULL_BRUSH);
                wc.lpszClassName = L"BrightnessOSDWindowClass";
                RegisterClassExW(&wc);
            }

            // Place above the taskbar, centered horizontally (like system volume OSD)
            HMONITOR hMon = MonitorFromWindow(NULL, MONITOR_DEFAULTTOPRIMARY);
            MONITORINFO mi = {sizeof(mi)};
            int x = 0, y = 0;
            if (GetMonitorInfoW(hMon, &mi)) {
                x = (mi.rcWork.left + mi.rcWork.right - W) / 2;
                y = mi.rcWork.bottom - H - 16;
            } else {
                int screenW = GetSystemMetrics(SM_CXSCREEN);
                int screenH = GetSystemMetrics(SM_CYSCREEN);
                x = (screenW - W) / 2;
                y = screenH - H - 60;
            }

            HWND hWnd = CreateWindowExW(
                WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_TOOLWINDOW | WS_EX_TOPMOST,
                L"BrightnessOSDWindowClass", L"",
                WS_POPUP,
                x, y, W, H,
                NULL, NULL, GetModuleHandle(NULL), NULL);

            if (!hWnd) {
                DWORD err = GetLastError();
                WriteLog(L"ShowBrightnessOSD: CreateWindowEx failed, err=" + std::to_wstring(err));
                SelectObject(hDC, hOldBmp);
                DeleteDC(hDC);
                DeleteObject(hBmp);
                return;
            }

            ShowWindow(hWnd, SW_SHOWNOACTIVATE);

            BLENDFUNCTION blend = {};
            blend.BlendOp = AC_SRC_OVER;
            blend.SourceConstantAlpha = 255;
            blend.AlphaFormat = AC_SRC_ALPHA;

            POINT ptSrc = {0, 0};
            SIZE size = {W, H};
            POINT ptDst = {x, y};
            BOOL ok = UpdateLayeredWindow(hWnd, NULL, &ptDst, &size, hDC, &ptSrc, 0, &blend, ULW_ALPHA);
            if (!ok) {
                WriteLog(L"ShowBrightnessOSD: UpdateLayeredWindow failed, err=" + std::to_wstring(GetLastError()));
            } else {
                WriteLog(L"ShowBrightnessOSD: UpdateLayeredWindow ok");
            }

            // Message loop for 1.2 seconds
            MSG msg;
            DWORD start = GetTickCount();
            while (GetTickCount() - start < 1200) {
                while (PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE)) {
                    TranslateMessage(&msg);
                    DispatchMessageW(&msg);
                }
                Sleep(10);
            }

            DestroyWindow(hWnd);
            SelectObject(hDC, hOldBmp);
            DeleteDC(hDC);
            DeleteObject(hBmp);
            WriteLog(L"ShowBrightnessOSD: finished");
        }).detach();
    }

    void SendBack()    { std::vector<INPUT> seq; PushWithModifier(seq, VK_MENU, VK_LEFT);  FlushInput(seq); }
    void SendForward() { std::vector<INPUT> seq; PushWithModifier(seq, VK_MENU, VK_RIGHT); FlushInput(seq); }
    void SendCopy()    { std::vector<INPUT> seq; PushWithModifier(seq, VK_CONTROL, 'C');  FlushInput(seq); }
    void SendPaste()   { std::vector<INPUT> seq; PushWithModifier(seq, VK_CONTROL, 'V');  FlushInput(seq); }
    void SendClose()   { std::vector<INPUT> seq; PushWithModifier(seq, VK_MENU, VK_F4);   FlushInput(seq); }
    void SendCut()     { std::vector<INPUT> seq; PushWithModifier(seq, VK_CONTROL, 'X');  FlushInput(seq); }

    // 发送 Esc 键
    void SendEsc()
    {
        INPUT inputs[2] = {};
        inputs[0].type = INPUT_KEYBOARD;
        inputs[0].ki.wVk = VK_ESCAPE;
        inputs[1].type = INPUT_KEYBOARD;
        inputs[1].ki.wVk = VK_ESCAPE;
        inputs[1].ki.dwFlags = KEYEVENTF_KEYUP;
        SendInput(2, inputs, sizeof(INPUT));
    }

    // 最小化前台窗口
    void MinimizeForeground()
    {
        HWND hwnd = GetForegroundWindow();
        if (hwnd)
            ShowWindowAsync(hwnd, SW_MINIMIZE);
    }

    // 最大化/还原切换
    void MaximizeToggleForeground()
    {
        HWND hwnd = GetForegroundWindow();
        if (!hwnd)
            return;
        WINDOWPLACEMENT wp = {sizeof(wp)};
        GetWindowPlacement(hwnd, &wp);
        if (wp.showCmd == SW_SHOWMAXIMIZED)
            ShowWindowAsync(hwnd, SW_RESTORE);
        else
            ShowWindowAsync(hwnd, SW_MAXIMIZE);
    }

    // 关闭所有与前台窗口同进程的窗口
    void CloseSimilarWindows()
    {
        HWND hwnd = GetForegroundWindow();
        if (!hwnd)
            return;
        DWORD pid = 0;
        GetWindowThreadProcessId(hwnd, &pid);
        if (!pid)
            return;

        // 枚举所有顶级窗口，对同进程的发送 WM_CLOSE
        struct EnumData
        {
            DWORD pid;
            std::vector<HWND> targets;
        };
        EnumData data{pid, {}};
        EnumWindows([](HWND h, LPARAM lp) -> BOOL {
            auto *d = reinterpret_cast<EnumData *>(lp);
            DWORD p = 0;
            GetWindowThreadProcessId(h, &p);
            if (p == d->pid && IsWindowVisible(h) && h != GetShellWindow())
                d->targets.push_back(h);
            return TRUE;
        }, reinterpret_cast<LPARAM>(&data));

        for (HWND h : data.targets)
            PostMessageW(h, WM_CLOSE, 0, 0);
    }

    // ---------------------------------------------------------------------------
    // 屏幕边缘滚轮：左侧调音量，右侧调亮度
    // ---------------------------------------------------------------------------

    // 音量调节：使用媒体键 VK_VOLUME_UP / VK_VOLUME_DOWN
    void AdjustVolume(bool up) {
        INPUT inputs[2] = {};
        inputs[0].type = INPUT_KEYBOARD;
        inputs[0].ki.wVk = up ? VK_VOLUME_UP : VK_VOLUME_DOWN;
        inputs[1].type = INPUT_KEYBOARD;
        inputs[1].ki.wVk = up ? VK_VOLUME_UP : VK_VOLUME_DOWN;
        inputs[1].ki.dwFlags = KEYEVENTF_KEYUP;
        SendInput(2, inputs, sizeof(INPUT));
    }

    // 媒体上一曲/下一曲：VK_MEDIA_PREV_TRACK / VK_MEDIA_NEXT_TRACK
    void AdjustMediaTrack(bool forward) {
        INPUT inputs[2] = {};
        inputs[0].type = INPUT_KEYBOARD;
        inputs[0].ki.wVk = forward ? VK_MEDIA_NEXT_TRACK : VK_MEDIA_PREV_TRACK;
        inputs[1].type = INPUT_KEYBOARD;
        inputs[1].ki.wVk = forward ? VK_MEDIA_NEXT_TRACK : VK_MEDIA_PREV_TRACK;
        inputs[1].ki.dwFlags = KEYEVENTF_KEYUP;
        SendInput(2, inputs, sizeof(INPUT));
    }

    // 音量/媒体键节流时间戳
    std::atomic<DWORD> g_lastVolumeTick{0};
    std::atomic<DWORD> g_lastMediaTick{0};

    // DispatchEdgeAction 的定义放在 BrightnessWorker 之后（依赖亮度模块的符号）

    // DDC/CI types (MinGW lacks these; define manually + load dxva2.dll dynamically)
    struct PHYSICAL_MONITOR {
        HANDLE hPhysicalMonitor;
        WCHAR szPhysicalMonitorDescription[128];
    };
    typedef BOOL(WINAPI* GetNumberOfPhysicalMonitorsFromHMONITORProc)(HMONITOR, LPDWORD);
    typedef BOOL(WINAPI* GetPhysicalMonitorsFromHMONITORProc)(HMONITOR, DWORD, PHYSICAL_MONITOR*);
    typedef BOOL(WINAPI* GetMonitorBrightnessProc)(HANDLE, LPDWORD, LPDWORD, LPDWORD);
    typedef BOOL(WINAPI* SetMonitorBrightnessProc)(HANDLE, DWORD);
    typedef BOOL(WINAPI* DestroyPhysicalMonitorsProc)(DWORD, PHYSICAL_MONITOR*);

    // ACPI IOCTL 亮度控制（适用于笔记本内置屏幕，DDC/CI 不支持时使用）
#ifndef IOCTL_VIDEO_QUERY_DISPLAY_BRIGHTNESS
    #define IOCTL_VIDEO_QUERY_DISPLAY_BRIGHTNESS 0x00230494
#endif
#ifndef IOCTL_VIDEO_SET_DISPLAY_BRIGHTNESS
    #define IOCTL_VIDEO_SET_DISPLAY_BRIGHTNESS 0x0023049C
#endif
    struct DISPLAY_BRIGHTNESS {
        UCHAR ucDisplayPolicy;
        UCHAR ucACBrightness;
        UCHAR ucDCBrightness;
    };

    // 亮度调节方案：0=未检测, 1=ACPI可用, 2=DDC/CI可用, -1=不可用
    // 预检测在程序启动时执行一次，滚轮事件只读此标志，避免重复调用可能有问题的API
    std::atomic<int> g_brightnessMethod{0};

    // 缓存 dxva2.dll（仅在预检测成功后才加载）
    HMODULE g_dxva2Module = nullptr;
    GetNumberOfPhysicalMonitorsFromHMONITORProc pGetNum = nullptr;
    GetPhysicalMonitorsFromHMONITORProc pGetPhys = nullptr;
    GetMonitorBrightnessProc pGetBright = nullptr;
    SetMonitorBrightnessProc pSetBright = nullptr;
    DestroyPhysicalMonitorsProc pDestroy = nullptr;

    // RAII wrapper to ensure DestroyPhysicalMonitors is always called
    struct PhysicalMonitorsGuard {
        DWORD count = 0;
        PHYSICAL_MONITOR* arr = nullptr;
        PhysicalMonitorsGuard(DWORD n, PHYSICAL_MONITOR* a) : count(n), arr(a) {}
        ~PhysicalMonitorsGuard() {
            if (arr && count > 0 && pDestroy) {
                pDestroy(count, arr);
            }
        }
        PhysicalMonitorsGuard(const PhysicalMonitorsGuard&) = delete;
        PhysicalMonitorsGuard& operator=(const PhysicalMonitorsGuard&) = delete;
    };

    // 亮度调节并发控制：同一时间只有一个工作线程
    std::atomic<bool> g_brightnessBusy{false};
    std::atomic<DWORD> g_lastBrightnessTick{0};
    std::atomic<bool> g_brightnessWorkerDone{false};
    std::atomic<int> g_pendingBrightnessDelta{0};

    std::wstring HresultToWString(HRESULT hr)
    {
        wchar_t buf[64];
        swprintf_s(buf, L"0x%08X", static_cast<unsigned int>(hr));
        return std::wstring(buf);
    }

    // RAII helper to connect to ROOT\WMI. Encapsulates COM init, IWbemServices
    // creation, authentication blanket, and cleanup. This removes a lot of
    // duplicated boilerplate from the WMI brightness functions.
    struct WmiConnection {
        IWbemServices* pSvc = nullptr;
        bool needUninit = false;
        bool ok = false;

        WmiConnection(const wchar_t* logPrefix)
        {
            // BrightnessWorker runs in a background thread without a message loop.
            // Use MTA so WMI synchronous calls do not require a message pump.
            HRESULT hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
            needUninit = SUCCEEDED(hr);
            if (FAILED(hr) && hr != RPC_E_CHANGED_MODE) {
                WriteLog(std::wstring(logPrefix) + L": CoInitializeEx failed, hr=" + HresultToWString(hr));
                return;
            }

            IWbemLocator* pLoc = nullptr;
            hr = CoCreateInstance(CLSID_WbemLocator, nullptr, CLSCTX_INPROC_SERVER,
                                  IID_IWbemLocator, reinterpret_cast<void**>(&pLoc));
            if (FAILED(hr)) {
                WriteLog(std::wstring(logPrefix) + L": CoCreateInstance failed, hr=" + HresultToWString(hr));
                cleanup();
                return;
            }

            BSTR ns = SysAllocString(L"ROOT\\WMI");
            hr = pLoc->ConnectServer(ns, nullptr, nullptr, nullptr, 0, nullptr, nullptr, &pSvc);
            SysFreeString(ns);
            pLoc->Release();
            if (FAILED(hr)) {
                WriteLog(std::wstring(logPrefix) + L": ConnectServer failed, hr=" + HresultToWString(hr));
                cleanup();
                return;
            }

            CoSetProxyBlanket(pSvc, RPC_C_AUTHN_WINNT, RPC_C_AUTHZ_NONE, nullptr,
                              RPC_C_AUTHN_LEVEL_CALL, RPC_C_IMP_LEVEL_IMPERSONATE,
                              nullptr, EOAC_NONE);
            ok = true;
        }

        ~WmiConnection()
        {
            cleanup();
        }

        WmiConnection(const WmiConnection&) = delete;
        WmiConnection& operator=(const WmiConnection&) = delete;

        explicit operator bool() const { return ok; }

    private:
        void cleanup()
        {
            if (pSvc) {
                pSvc->Release();
                pSvc = nullptr;
            }
            if (needUninit) {
                CoUninitialize();
                needUninit = false;
            }
        }
    };

    // WMI brightness helpers (fallback for laptops where ACPI \.\LCD and DDC/CI fail)
    bool WmiSetBrightness(int percent)
    {
        if (percent < 0) percent = 0;
        if (percent > 100) percent = 100;

        WmiConnection conn(L"WmiSetBrightness");
        if (!conn) return false;

        // Query the single instance path so we can call the method on the instance
        IEnumWbemClassObject* pEnum = nullptr;
        BSTR queryLang = SysAllocString(L"WQL");
        BSTR query = SysAllocString(L"SELECT * FROM WmiMonitorBrightnessMethods");
        HRESULT hr = conn.pSvc->ExecQuery(queryLang, query, WBEM_FLAG_FORWARD_ONLY, nullptr, &pEnum);
        SysFreeString(queryLang);
        SysFreeString(query);
        if (FAILED(hr)) {
            WriteLog(L"WmiSetBrightness: ExecQuery failed, hr=" + HresultToWString(hr));
            return false;
        }

        IWbemClassObject* pInstance = nullptr;
        ULONG uReturn = 0;
        hr = pEnum->Next(5000, 1, &pInstance, &uReturn);
        pEnum->Release();
        if (FAILED(hr) || uReturn == 0 || !pInstance) {
            WriteLog(L"WmiSetBrightness: Next failed or no instance, hr=" + HresultToWString(hr) + L", uReturn=" + std::to_wstring(uReturn));
            return false;
        }

        // Build object path from __PATH property
        VARIANT vPath;
        VariantInit(&vPath);
        hr = pInstance->Get(L"__PATH", 0, &vPath, nullptr, nullptr);
        if (FAILED(hr) || vPath.vt != VT_BSTR) {
            WriteLog(L"WmiSetBrightness: Get __PATH failed, hr=" + HresultToWString(hr) + L", vt=" + std::to_wstring(vPath.vt));
            VariantClear(&vPath);
            pInstance->Release();
            return false;
        }
        std::wstring objPath(vPath.bstrVal);
        VariantClear(&vPath);
        pInstance->Release();

        IWbemClassObject* pClass = nullptr;
        BSTR className = SysAllocString(L"WmiMonitorBrightnessMethods");
        hr = conn.pSvc->GetObject(className, 0, nullptr, &pClass, nullptr);
        SysFreeString(className);
        if (FAILED(hr)) {
            WriteLog(L"WmiSetBrightness: GetObject failed, hr=" + HresultToWString(hr));
            return false;
        }

        IWbemClassObject* pInParamsDef = nullptr;
        BSTR methodName = SysAllocString(L"WmiSetBrightness");
        hr = pClass->GetMethod(methodName, 0, &pInParamsDef, nullptr);
        if (FAILED(hr)) {
            WriteLog(L"WmiSetBrightness: GetMethod failed, hr=" + HresultToWString(hr));
            SysFreeString(methodName);
            pClass->Release();
            return false;
        }

        IWbemClassObject* pInParams = nullptr;
        hr = pInParamsDef->SpawnInstance(0, &pInParams);
        pInParamsDef->Release();
        SysFreeString(methodName);
        if (FAILED(hr)) {
            WriteLog(L"WmiSetBrightness: SpawnInstance failed, hr=" + HresultToWString(hr));
            pClass->Release();
            return false;
        }

        VARIANT vTimeout, vBrightness;
        VariantInit(&vTimeout);
        VariantInit(&vBrightness);
        vTimeout.vt = VT_I4;
        vTimeout.lVal = 1;
        vBrightness.vt = VT_UI1;
        vBrightness.bVal = static_cast<BYTE>(percent);
        pInParams->Put(L"Timeout", 0, &vTimeout, 0);
        pInParams->Put(L"Brightness", 0, &vBrightness, 0);

        BSTR objPathBstr = SysAllocString(objPath.c_str());
        BSTR methodName2 = SysAllocString(L"WmiSetBrightness");
        hr = conn.pSvc->ExecMethod(objPathBstr, methodName2, 0, nullptr, pInParams, nullptr, nullptr);
        WriteLog(L"WmiSetBrightness: ExecMethod target=" + objPath + L", percent=" + std::to_wstring(percent)
                 + L", hr=" + HresultToWString(hr));
        SysFreeString(objPathBstr);
        SysFreeString(methodName2);

        VariantClear(&vTimeout);
        VariantClear(&vBrightness);
        pInParams->Release();
        pClass->Release();

        return SUCCEEDED(hr);
    }

    bool WmiDetectBrightnessSupport()
    {
        WmiConnection conn(L"DetectBrightnessSupport");
        if (!conn) return false;
        WriteLog(L"DetectBrightnessSupport: WMI ConnectServer ok");

        IEnumWbemClassObject* pEnumerator = nullptr;
        BSTR queryLang = SysAllocString(L"WQL");
        BSTR query = SysAllocString(L"SELECT * FROM WmiMonitorBrightness");
        HRESULT hr = conn.pSvc->ExecQuery(queryLang, query, WBEM_FLAG_FORWARD_ONLY, nullptr, &pEnumerator);
        SysFreeString(queryLang);
        SysFreeString(query);

        if (FAILED(hr)) {
            WriteLog(L"DetectBrightnessSupport: WMI ExecQuery failed, hr=" + HresultToWString(hr));
            return false;
        }

        bool found = false;
        if (pEnumerator) {
            IWbemClassObject* pObj = nullptr;
            ULONG uReturn = 0;
            hr = pEnumerator->Next(5000, 1, &pObj, &uReturn);  // 5 second timeout
            if (SUCCEEDED(hr) && uReturn > 0) {
                found = true;
                pObj->Release();
                WriteLog(L"DetectBrightnessSupport: WMI WmiMonitorBrightness found");
            } else {
                WriteLog(L"DetectBrightnessSupport: WMI WmiMonitorBrightness not found, hr=" + HresultToWString(hr) + L", uReturn=" + std::to_wstring(uReturn));
            }
            pEnumerator->Release();
        }
        return found;
    }

    bool WmiQueryCurrentBrightness(int& current)
    {
        current = -1;
        WmiConnection conn(L"WmiQueryCurrentBrightness");
        if (!conn) return false;

        IEnumWbemClassObject* pEnumerator = nullptr;
        BSTR queryLang = SysAllocString(L"WQL");
        BSTR query = SysAllocString(L"SELECT CurrentBrightness FROM WmiMonitorBrightness");
        HRESULT hr = conn.pSvc->ExecQuery(queryLang, query, WBEM_FLAG_FORWARD_ONLY, nullptr, &pEnumerator);
        SysFreeString(queryLang);
        SysFreeString(query);

        bool ok = false;
        if (SUCCEEDED(hr) && pEnumerator) {
            IWbemClassObject* pObj = nullptr;
            ULONG uReturn = 0;
            hr = pEnumerator->Next(5000, 1, &pObj, &uReturn);
            if (SUCCEEDED(hr) && uReturn > 0 && pObj) {
                VARIANT v;
                VariantInit(&v);
                hr = pObj->Get(L"CurrentBrightness", 0, &v, nullptr, nullptr);
                if (SUCCEEDED(hr) && (v.vt == VT_UI1 || v.vt == VT_I4)) {
                    current = (v.vt == VT_UI1) ? v.bVal : v.lVal;
                    ok = true;
                }
                VariantClear(&v);
                pObj->Release();
            }
            pEnumerator->Release();
        }
        return ok;
    }

    // 预检测：检测系统支持哪种亮度调节方案（在启动时独立线程中执行一次）
    void DetectBrightnessSupport() {
        WriteLog(L"DetectBrightnessSupport: started");

        // 检测 ACPI：尝试打开 \\.\LCD 设备并查询亮度
        HANDLE hLCD = CreateFileW(L"\\\\.\\LCD", GENERIC_READ | GENERIC_WRITE,
                                  0, nullptr, OPEN_EXISTING, 0, nullptr);
        if (hLCD != INVALID_HANDLE_VALUE) {
            DISPLAY_BRIGHTNESS db = {};
            DWORD bytesReturned = 0;
            if (DeviceIoControl(hLCD, IOCTL_VIDEO_QUERY_DISPLAY_BRIGHTNESS,
                                nullptr, 0, &db, sizeof(db), &bytesReturned, nullptr)) {
                CloseHandle(hLCD);
                WriteLog(L"DetectBrightnessSupport: ACPI (\\.\\LCD) available, cur=" + std::to_wstring(db.ucACBrightness));
                g_brightnessMethod = 1;  // ACPI 可用
                return;
            }
            WriteLog(L"DetectBrightnessSupport: ACPI DeviceIoControl failed, err=" + std::to_wstring(GetLastError()));
            CloseHandle(hLCD);
        } else {
            WriteLog(L"DetectBrightnessSupport: ACPI \\.\\LCD open failed, err=" + std::to_wstring(GetLastError()));
        }

        // 检测 DDC/CI：加载 dxva2.dll 并尝试查询亮度
        g_dxva2Module = LoadLibraryW(L"dxva2.dll");
        if (g_dxva2Module) {
            pGetNum = (GetNumberOfPhysicalMonitorsFromHMONITORProc)GetProcAddress(g_dxva2Module, "GetNumberOfPhysicalMonitorsFromHMONITOR");
            pGetPhys = (GetPhysicalMonitorsFromHMONITORProc)GetProcAddress(g_dxva2Module, "GetPhysicalMonitorsFromHMONITOR");
            pGetBright = (GetMonitorBrightnessProc)GetProcAddress(g_dxva2Module, "GetMonitorBrightness");
            pSetBright = (SetMonitorBrightnessProc)GetProcAddress(g_dxva2Module, "SetMonitorBrightness");
            pDestroy = (DestroyPhysicalMonitorsProc)GetProcAddress(g_dxva2Module, "DestroyPhysicalMonitors");

            if (pGetNum && pGetPhys && pGetBright && pSetBright && pDestroy) {
                HMONITOR hMon = MonitorFromPoint({0, 0}, MONITOR_DEFAULTTOPRIMARY);
                if (hMon) {
                    DWORD numPhysical = 0;
                    if (pGetNum(hMon, &numPhysical) && numPhysical > 0) {
                        std::vector<PHYSICAL_MONITOR> phys(numPhysical);
                        PhysicalMonitorsGuard guard(numPhysical, phys.data());
                        if (pGetPhys(hMon, numPhysical, phys.data())) {
                            DWORD cur = 0, minV = 0, maxV = 0;
                            if (pGetBright(phys[0].hPhysicalMonitor, &minV, &cur, &maxV)) {
                                WriteLog(L"DetectBrightnessSupport: DDC/CI available, numPhysical=" + std::to_wstring(numPhysical)
                                         + L", cur=" + std::to_wstring(cur) + L", range=" + std::to_wstring(minV) + L"-" + std::to_wstring(maxV));
                                g_brightnessMethod = 2;  // DDC/CI 可用
                                return;
                            } else {
                                WriteLog(L"DetectBrightnessSupport: DDC/CI GetMonitorBrightness failed, err=" + std::to_wstring(GetLastError()));
                            }
                        } else {
                            WriteLog(L"DetectBrightnessSupport: DDC/CI GetPhysicalMonitorsFromHMONITOR failed, err=" + std::to_wstring(GetLastError()));
                        }
                    } else {
                        WriteLog(L"DetectBrightnessSupport: DDC/CI GetNumberOfPhysicalMonitorsFromHMONITOR failed or count=0, err=" + std::to_wstring(GetLastError()));
                    }
                } else {
                    WriteLog(L"DetectBrightnessSupport: MonitorFromPoint failed");
                }
            } else {
                WriteLog(L"DetectBrightnessSupport: dxva2.dll exports missing");
            }
        } else {
            WriteLog(L"DetectBrightnessSupport: dxva2.dll load failed, err=" + std::to_wstring(GetLastError()));
        }

        // 最后尝试 WMI（适用于部分笔记本内屏）
        if (WmiDetectBrightnessSupport()) {
            WriteLog(L"DetectBrightnessSupport: WMI available");
            g_brightnessMethod = 3;  // WMI 可用
            return;
        }
        WriteLog(L"DetectBrightnessSupport: WMI not available");

        WriteLog(L"DetectBrightnessSupport: no brightness method available");
        g_brightnessMethod = -1;  // 不可用
    }

    // 亮度调节工作函数（在独立线程中执行，不阻塞钩子线程）
    // 通过 g_pendingBrightnessDelta 累积快速滚动的步数，一次性调整，避免丢步。
    void BrightnessWorker() {
        int method = g_brightnessMethod.load();
        WriteLog(L"BrightnessWorker: started, method=" + std::to_wstring(method));

        bool anyOk = false;
        int finalTarget = -1;

        while (true) {
            int delta = g_pendingBrightnessDelta.exchange(0);
            if (delta == 0) break;

            bool up = delta > 0;
            int steps = std::min(delta < 0 ? -delta : delta, 20);
            WriteLog(L"BrightnessWorker: processing delta=" + std::to_wstring(delta)
                     + L", up=" + std::to_wstring(up) + L", steps=" + std::to_wstring(steps));

            if (method == 1) {
                // ACPI IOCTL
                HANDLE hLCD = CreateFileW(L"\\\\.\\LCD", GENERIC_READ | GENERIC_WRITE,
                                          0, nullptr, OPEN_EXISTING, 0, nullptr);
                if (hLCD != INVALID_HANDLE_VALUE) {
                    DISPLAY_BRIGHTNESS db = {};
                    DWORD bytesReturned = 0;
                    if (DeviceIoControl(hLCD, IOCTL_VIDEO_QUERY_DISPLAY_BRIGHTNESS,
                                        nullptr, 0, &db, sizeof(db), &bytesReturned, nullptr)) {
                        int cur = db.ucACBrightness;
                        int target = up ? std::min(cur + 5 * steps, 100) : std::max(cur - 5 * steps, 0);
                        db.ucDisplayPolicy = 0;
                        db.ucACBrightness = static_cast<UCHAR>(target);
                        db.ucDCBrightness = static_cast<UCHAR>(target);
                        BOOL ok = DeviceIoControl(hLCD, IOCTL_VIDEO_SET_DISPLAY_BRIGHTNESS,
                                                  &db, sizeof(db), nullptr, 0, &bytesReturned, nullptr);
                        WriteLog(L"BrightnessWorker: ACPI set " + std::to_wstring(cur) + L" -> " + std::to_wstring(target)
                                 + L", ok=" + std::to_wstring(ok) + L", err=" + std::to_wstring(GetLastError()));
                        if (ok) { anyOk = true; finalTarget = target; }
                    } else {
                        WriteLog(L"BrightnessWorker: ACPI query failed, err=" + std::to_wstring(GetLastError()));
                    }
                    CloseHandle(hLCD);
                } else {
                    WriteLog(L"BrightnessWorker: ACPI open failed, err=" + std::to_wstring(GetLastError()));
                }
            } else if (method == 2) {
                // DDC/CI
                HMONITOR hMon = MonitorFromPoint({0, 0}, MONITOR_DEFAULTTOPRIMARY);
                if (hMon) {
                    DWORD numPhysical = 0;
                    if (pGetNum(hMon, &numPhysical) && numPhysical > 0) {
                        std::vector<PHYSICAL_MONITOR> phys(numPhysical);
                        PhysicalMonitorsGuard guard(numPhysical, phys.data());
                        if (pGetPhys(hMon, numPhysical, phys.data())) {
                            for (DWORD i = 0; i < numPhysical; i++) {
                                DWORD cur = 0, minV = 0, maxV = 0;
                                if (pGetBright(phys[i].hPhysicalMonitor, &minV, &cur, &maxV) && maxV > minV) {
                                    DWORD step = (maxV - minV) / 20;
                                    if (step == 0) step = 1;
                                    DWORD target = up
                                        ? std::min(cur + step * steps, maxV)
                                        : (cur > minV + step * steps ? cur - step * steps : minV);
                                    BOOL ok = pSetBright(phys[i].hPhysicalMonitor, target);
                                    WriteLog(L"BrightnessWorker: DDC/CI monitor=" + std::to_wstring(i)
                                             + L", range=" + std::to_wstring(minV) + L"-" + std::to_wstring(maxV)
                                             + L", cur=" + std::to_wstring(cur) + L" -> " + std::to_wstring(target)
                                             + L", ok=" + std::to_wstring(ok) + L", err=" + std::to_wstring(GetLastError()));
                                    if (ok) { anyOk = true; finalTarget = static_cast<int>((target - minV) * 100 / (maxV - minV)); }
                                } else {
                                    WriteLog(L"BrightnessWorker: DDC/CI GetMonitorBrightness failed for monitor=" + std::to_wstring(i)
                                             + L", err=" + std::to_wstring(GetLastError()));
                                }
                            }
                        } else {
                            WriteLog(L"BrightnessWorker: DDC/CI GetPhysicalMonitorsFromHMONITOR failed, err=" + std::to_wstring(GetLastError()));
                        }
                    } else {
                        WriteLog(L"BrightnessWorker: DDC/CI GetNumberOfPhysicalMonitorsFromHMONITOR failed or count=0, err=" + std::to_wstring(GetLastError()));
                    }
                } else {
                    WriteLog(L"BrightnessWorker: DDC/CI MonitorFromPoint failed");
                }
            } else if (method == 3) {
                // WMI（笔记本内屏常用）
                // 每次调节前先查询当前真实亮度，避免与系统/键盘调节不同步
                int cur = 50;
                if (!WmiQueryCurrentBrightness(cur)) {
                    WriteLog(L"BrightnessWorker: WMI query current brightness failed, fallback to 50");
                    cur = 50;
                }
                int target = up ? std::min(cur + 5 * steps, 100) : std::max(cur - 5 * steps, 0);
                bool ok = WmiSetBrightness(target);
                WriteLog(L"BrightnessWorker: WMI set " + std::to_wstring(cur) + L" -> " + std::to_wstring(target)
                         + L", ok=" + std::to_wstring(ok));
                if (ok) { anyOk = true; finalTarget = target; }
            }

            // 短暂停顿让新滚轮事件继续累积，避免连续 spawn 多个 worker
            Sleep(60);
        }

        if (anyOk && finalTarget >= 0) {
            ShowBrightnessOSD(finalTarget);
        }

        WriteLog(L"BrightnessWorker: finished");
        g_brightnessWorkerDone = true;
        g_brightnessBusy = false;
    }

    // Watchdog: if BrightnessWorker hangs (DDC/CI/ACPI driver misbehaves),
    // release the lock after a generous timeout. Do NOT disable brightness
    // permanently, because legitimate WMI calls can occasionally be slow.
    void BrightnessWatchdog() {
        Sleep(8000);
        if (!g_brightnessWorkerDone.load()) {
            WriteLog(L"BrightnessWatchdog: timeout, releasing brightness lock");
            g_brightnessBusy = false;
        }
    }

    // 调度一次边缘动作。actionType: "volume" / "brightness" / "media_track" / "none"
    // up=true 表示滚轮向上（增大/前进），false 表示向下（减小/后退）
    void DispatchEdgeAction(const std::string &actionType, bool up)
    {
        if (actionType == "volume")
        {
            DWORD now = GetTickCount();
            if (now - g_lastVolumeTick.exchange(now) >= 50)
                AdjustVolume(up);
        }
        else if (actionType == "media_track")
        {
            DWORD now = GetTickCount();
            if (now - g_lastMediaTick.exchange(now) >= 100)
                AdjustMediaTrack(up);
        }
        else if (actionType == "brightness")
        {
            int method = g_brightnessMethod.load();
            if (method > 0)
            {
                g_pendingBrightnessDelta.fetch_add(up ? 1 : -1);
                DWORD now = GetTickCount();
                DWORD last = g_lastBrightnessTick.load();
                if (now - last >= 80)
                {
                    if (g_lastBrightnessTick.compare_exchange_strong(last, now))
                    {
                        bool expected = false;
                        if (g_brightnessBusy.compare_exchange_strong(expected, true))
                        {
                            try
                            {
                                g_brightnessWorkerDone = false;
                                std::thread(BrightnessWatchdog).detach();
                                std::thread(BrightnessWorker).detach();
                            }
                            catch (...)
                            {
                                g_brightnessBusy = false;
                                g_brightnessWorkerDone = true;
                            }
                        }
                    }
                }
            }
        }
        // "none" 或未知：什么都不做
    }

    // 检查鼠标是否在屏幕左/右边缘（宽度从配置读取）
    bool IsAtScreenEdge(POINT pt, bool leftEdge) {
        HMONITOR hMon = MonitorFromPoint(pt, MONITOR_DEFAULTTONULL);
        if (!hMon) return false;
        MONITORINFO mi = {sizeof(mi)};
        if (!GetMonitorInfoW(hMon, &mi)) return false;
        const int edgeWidth = GetEdgeWidth();
        if (leftEdge) {
            return pt.x >= mi.rcMonitor.left && pt.x <= mi.rcMonitor.left + edgeWidth;
        } else {
            return pt.x >= mi.rcMonitor.right - edgeWidth && pt.x <= mi.rcMonitor.right;
        }
    }

    LRESULT CALLBACK LowLevelMouseProc(int nCode, WPARAM wParam, LPARAM lParam)
    {
        if (nCode < 0)
            return CallNextHookEx(g_mouseHook, nCode, wParam, lParam);

        auto *pMouse = (MSLLHOOKSTRUCT *)lParam;
        if (pMouse->flags & LLMHF_INJECTED)
            return CallNextHookEx(g_mouseHook, nCode, wParam, lParam);

        // 如果点击在截图窗口上，跳过处理（支持多个截图窗口同时存在）
        if (g_screenshotCount > 0)
        {
            HWND hWnd = WindowFromPoint(pMouse->pt);
            wchar_t cls[64];
            if (GetClassNameW(hWnd, cls, 64) > 0 && wcscmp(cls, kScreenshotClass) == 0)
            {
                return CallNextHookEx(g_mouseHook, nCode, wParam, lParam);
            }
        }

        switch (wParam)
        {
        case WM_MOUSEWHEEL:
            // 屏幕左/右边缘滚轮：动作由 settings.json 的 edge 段决定
            if (IsAtScreenEdge(pMouse->pt, true)) {
                std::string action = GetEdgeAction("left");
                bool up = (short)HIWORD(pMouse->mouseData) > 0;
                DispatchEdgeAction(action, up);
                // "none" 时放行滚轮，其他动作消费
                if (action == "none")
                    break;
                return 1;
            }
            if (IsAtScreenEdge(pMouse->pt, false)) {
                std::string action = GetEdgeAction("right");
                bool up = (short)HIWORD(pMouse->mouseData) > 0;
                DispatchEdgeAction(action, up);
                if (action == "none")
                    break;
                return 1;
            }
            break;  // 不在边缘，放行

        case WM_RBUTTONDOWN:
            g_rbuttonDown = true;
            // 缓存前台进程名，本次手势周期内复用，避免 BUTTONUP 时再调一次 GetForegroundProcessName
            g_gestureProcessName = GetForegroundProcessName();
            // 屏蔽列表中的进程：不进入手势模式，让原生右键菜单生效
            g_gestureBlocked = IsForegroundBlocked(g_gestureProcessName);
            if (g_gestureBlocked)
                break;
            g_gestureActive = false;
            g_gestureStart = pMouse->pt;
            g_gestureLast = pMouse->pt;
            g_gesturePoints.clear();
            g_gesturePoints.push_back(pMouse->pt);
            return 1; // consume to suppress context menu; re-injected on RBUTTONUP if no gesture

        case WM_MOUSEMOVE:
            if (!g_rbuttonDown || g_gestureBlocked)
                break;
            {
                int dx = pMouse->pt.x - g_gestureStart.x;
                int dy = abs(pMouse->pt.y - g_gestureStart.y);
                if (!g_gestureActive && (abs(dx) > 8 || dy > 8))
                {
                    g_gestureActive = true;
                    ShowOverlay();
                }
                if (g_gestureActive)
                {
                    GestureVisual gv = GetGestureVisual();
                    DrawAlphaLine(g_gestureLast.x - g_workX, g_gestureLast.y - g_workY,
                                  pMouse->pt.x - g_workX, pMouse->pt.y - g_workY,
                                  gv.r, gv.g, gv.b, 200, gv.width);
                    UpdateOverlay();
                    g_gestureLast = pMouse->pt;
                    g_gesturePoints.push_back(pMouse->pt);
                }
            }
            // Don't consume WM_MOUSEMOVE; let the system process cursor movement
            break;

        case WM_RBUTTONUP:
            if (!g_rbuttonDown)
                break;
            g_rbuttonDown = false;
            // 屏蔽状态下放行原生右键，不做手势识别
            if (g_gestureBlocked)
            {
                g_gestureBlocked = false;
                break;
            }
            if (g_gestureActive)
            {
                // Try rectangle detection first
                RECT rect;
                if (DetectRectangle(g_gesturePoints, rect))
                {
                    HideOverlay();
                    g_gestureActive = false;
                    g_gesturePoints.clear();
                    ShowScreenshot(rect);
                    return 1;
                }

                // Not a rectangle - fall back to direction gestures (查表，由 settings.json 驱动)
                int dx = pMouse->pt.x - g_gestureStart.x;
                int dy = pMouse->pt.y - g_gestureStart.y;
                std::string dir = DetectGestureDirection(dx, dy);
                if (!dir.empty())
                {
                    bool hit = FindAndExecuteGesture(dir, g_gestureProcessName);
                    // G3: 命中手势时用 successColor 重绘最后一段轨迹作为成功反馈
                    if (hit)
                    {
                        GestureVisual gv = GetGestureVisual();
                        if (g_gesturePoints.size() >= 2)
                        {
                            const POINT &p0 = g_gesturePoints[g_gesturePoints.size() - 2];
                            const POINT &p1 = g_gesturePoints[g_gesturePoints.size() - 1];
                            DrawAlphaLine(p0.x - g_workX, p0.y - g_workY,
                                          p1.x - g_workX, p1.y - g_workY,
                                          gv.sr, gv.sg, gv.sb, 220, gv.width);
                            UpdateOverlay();
                        }
                    }
                }
                HideOverlay();
                g_gestureActive = false;
                g_gesturePoints.clear();
                return 1;
            }
            // No gesture: defer right-click simulation to outside the hook callback.
            // Calling SendInput inside a low-level hook callback causes context menu
            // issues in Electron/Chromium apps (VSCode). PostThreadMessageW schedules
            // the simulation on the hook thread's message loop, safely outside the callback.
            if (g_hookThreadId)
            {
                PostThreadMessageW(g_hookThreadId, WM_SIMULATE_RCLICK, 0, 0);
            }
            return 1;
        }
        return CallNextHookEx(g_mouseHook, nCode, wParam, lParam);
    }

    // ---------------------------------------------------------------------------
    // Tray icon
    // ---------------------------------------------------------------------------
    void AddTrayIcon()
    {
        g_nid = {};
        g_nid.cbSize = sizeof(NOTIFYICONDATAW);
        g_nid.hWnd = g_hWnd;
        g_nid.uID = 1;
        g_nid.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP;
        g_nid.uCallbackMessage = WM_TRAYICON;
        g_nid.hIcon = (HICON)LoadImageW(g_hHookInstance, MAKEINTRESOURCEW(101),
                                        IMAGE_ICON, 0, 0, LR_DEFAULTSIZE);
        wcscpy_s(g_nid.szTip, L"CapsCursor - Right-click for menu");

        if (!Shell_NotifyIconW(NIM_ADD, &g_nid))
        {
            return;
        }

        g_nid.uFlags = NIF_INFO;
        wcscpy_s(g_nid.szInfoTitle, L"CapsCursor");
        wcscpy_s(g_nid.szInfo, L"Started. Right-click tray icon for menu.");
        g_nid.dwInfoFlags = NIIF_INFO;
        g_nid.uTimeout = 3000;
        Shell_NotifyIconW(NIM_MODIFY, &g_nid);
    }

    void RemoveTrayIcon()
    {
        Shell_NotifyIconW(NIM_DELETE, &g_nid);
    }

    // ---------------------------------------------------------------------------
    // Window procedure
    // ---------------------------------------------------------------------------
    LRESULT CALLBACK WndProc(HWND hWnd, UINT message, WPARAM wParam, LPARAM lParam)
    {
        if (message == WM_TASKBAR_CREATED)
        {
            AddTrayIcon();
            return 0;
        }

        switch (message)
        {
        case WM_TRAYICON:
            if (lParam == WM_RBUTTONUP || lParam == WM_CONTEXTMENU)
            {
                POINT pt;
                GetCursorPos(&pt);

                HMENU hMenu = CreatePopupMenu();
                AppendMenuW(hMenu, MF_STRING, ID_TRAY_SETTINGS, L"Settings");
                AppendMenuW(hMenu, MF_SEPARATOR, 0, nullptr);
                AppendMenuW(hMenu, MF_STRING, ID_TRAY_EXIT, L"Exit");

                SetForegroundWindow(hWnd);
                TrackPopupMenu(hMenu, TPM_RIGHTALIGN | TPM_BOTTOMALIGN,
                               pt.x, pt.y, 0, hWnd, nullptr);
                DestroyMenu(hMenu);
                PostMessageW(hWnd, WM_NULL, 0, 0);
            }
            break;

        case WM_COMMAND:
            if (LOWORD(wParam) == ID_TRAY_SETTINGS)
            {
                OpenSettingsPage();
            }
            else if (LOWORD(wParam) == ID_TRAY_EXIT)
            {
                DestroyWindow(hWnd);
            }
            break;

        case WM_DESTROY:
            RemoveTrayIcon();
            PostQuitMessage(0);
            break;

        default:
            return DefWindowProcW(hWnd, message, wParam, lParam);
        }
        return 0;
    }

    // ---------------------------------------------------------------------------
    // Settings file watcher - reloads settings when settings.json changes
    // ---------------------------------------------------------------------------
    std::atomic<bool> g_watchRunning{false};
    std::thread g_watchThread;

    void SettingsWatchThread()
    {
        std::wstring path = GetSettingsPath();
        std::wstring dir = path.substr(0, path.find_last_of(L"\\/") + 1);

        while (g_watchRunning)
        {
            HANDLE hChange = FindFirstChangeNotificationW(
                dir.c_str(), FALSE, FILE_NOTIFY_CHANGE_LAST_WRITE);
            if (hChange == INVALID_HANDLE_VALUE || hChange == nullptr)
            {
                Sleep(5000);
                continue;
            }

            DWORD wait = WaitForSingleObject(hChange, 5000);
            FindCloseChangeNotification(hChange);

            if (wait == WAIT_OBJECT_0 && g_watchRunning)
            {
                // Small delay to let the file write complete
                Sleep(300);
                LoadSettingsFile();
            }
        }
    }

    void StartSettingsWatcher()
    {
        if (g_watchRunning)
            return;
        g_watchRunning = true;
        g_watchThread = std::thread(SettingsWatchThread);
    }

    void StopSettingsWatcher()
    {
        if (!g_watchRunning)
            return;
        g_watchRunning = false;
        if (g_watchThread.joinable())
        {
            g_watchThread.join();
        }
    }

    // Release dynamically loaded libraries and unregister window classes on exit.
    void CleanupApplication(HINSTANCE hInstance)
    {
        if (g_dxva2Module)
        {
            FreeLibrary(g_dxva2Module);
            g_dxva2Module = nullptr;
        }
        // Best-effort cleanup; any remaining windows are destroyed by the OS
        // when the process terminates.
        UnregisterClassW(kOverlayClass, hInstance);
        UnregisterClassW(kScreenshotClass, hInstance);
        UnregisterClassW(kClassName, hInstance);
    }

} // namespace

// -----------------------------------------------------------------------------
int WINAPI wWinMain(HINSTANCE hInstance, HINSTANCE, LPWSTR, int)
{
    HANDLE hMutex = CreateMutexW(nullptr, TRUE, kMutexName);
    if (GetLastError() == ERROR_ALREADY_EXISTS)
    {
        MessageBoxW(nullptr, L"CapsCursor is already running.", L"CapsCursor", MB_OK | MB_ICONINFORMATION);
        if (hMutex)
            CloseHandle(hMutex);
        return 0;
    }

    // Make the process DPI-aware so that mouse coordinates and
    // overlay window coordinates are in the same physical pixel space
    SetProcessDPIAware();

    // Load settings
    LoadSettingsFile();
    // 若 settings.json 不存在（首次运行或被删除），原子创建一个空对象文件。
    // 用 CREATE_NEW 标志：仅当文件不存在时才创建，避免与 CapSetting.exe 同时创建时互相覆盖。
    {
        wchar_t exePath[MAX_PATH];
        GetModuleFileNameW(nullptr, exePath, MAX_PATH);
        std::wstring p(exePath);
        p = p.substr(0, p.find_last_of(L"\\/") + 1) + L"settings.json";
        HANDLE h = CreateFileW(p.c_str(), GENERIC_WRITE, 0, nullptr,
                               CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (h != INVALID_HANDLE_VALUE) {
            const char* def = "{}";
            DWORD written = 0;
            WriteFile(h, def, 2, &written, nullptr);
            CloseHandle(h);
        }
        // 若文件已存在（ERROR_FILE_EXISTS），直接跳过，使用现有配置
    }
    StartSettingsWatcher();

    WM_TASKBAR_CREATED = RegisterWindowMessageW(L"TaskbarCreated");
    g_hHookInstance = hInstance;

    WNDCLASSEXW wc = {};
    wc.cbSize = sizeof(WNDCLASSEXW);
    wc.lpfnWndProc = WndProc;
    wc.hInstance = hInstance;
    wc.hIcon = (HICON)LoadImageW(hInstance, MAKEINTRESOURCEW(101),
                                 IMAGE_ICON, 0, 0, LR_DEFAULTSIZE);
    wc.hIconSm = (HICON)LoadImageW(hInstance, MAKEINTRESOURCEW(101),
                                   IMAGE_ICON, 16, 16, LR_DEFAULTCOLOR);
    wc.lpszClassName = kClassName;
    if (!RegisterClassExW(&wc))
    {
        MessageBoxW(nullptr, L"Failed to register window class.", L"CapsCursor", MB_OK | MB_ICONERROR);
        return 1;
    }

    g_hWnd = CreateWindowExW(0, kClassName, L"CapsCursor",
                             0, 0, 0, 0, 0,
                             HWND_MESSAGE, nullptr, hInstance, nullptr);
    if (!g_hWnd)
    {
        MessageBoxW(nullptr, L"Failed to create message window.", L"CapsCursor", MB_OK | MB_ICONERROR);
        return 1;
    }

    AddTrayIcon();

    StartHookThread();

    // 启动时预检测亮度调节方案（独立线程，不阻塞主线程）
    std::thread(DetectBrightnessSupport).detach();

    MSG msg;
    while (GetMessageW(&msg, nullptr, 0, 0))
    {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    StopSettingsWatcher();
    StopHookThread();
    CleanupApplication(hInstance);
    if (hMutex)
    {
        ReleaseMutex(hMutex);
        CloseHandle(hMutex);
    }
    return static_cast<int>(msg.wParam);
}