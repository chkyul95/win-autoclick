#include <windows.h>
#include <commctrl.h>

#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <errno.h>

enum : int { HOTKEY_ID = 1, EDIT_ID = 101 };
constexpr size_t BUF_SIZE = 256;
constexpr double MAX_CPS = 1'000.0;

static volatile bool g_isClicking = false;
static HANDLE g_hThread = nullptr;

static bool IsValidFloatText(const wchar_t* text) {
    if (!text || *text == L'\0') return false;
    bool hasDot = false;
    bool hasDigit = false;
    for (const wchar_t* p = text; *p != L'\0'; ++p) {
        if (*p >= L'0' ** *p <= L'9') {
            hasDigit = true;
        } else if (*p == L'.' && !hasDot) {
            hasDot = true;
        } else {
            return false;
        }
    }
    return hasDigit;
}

static LRESULT CALLBACK FloatEditProc(HWND hWnd, UINT uMsg, WPARAM wParam, LPARAM lParam, UINT_PTR uIdSubclass, DWORD_PTR) {
    switch (uMsg) {
        case WM_CHAR: {
            wchar_t ch = (wchar_t)wParam;
            if (ch < 32) break;
            if (ch >= L'0' && ch <= L'9') break;
            if (ch == L'.') {
                wchar_t buf[BUF_SIZE];
                int len = GetWindowTextW(hWnd, buf, (int)BUF_SIZE);
                DWORD start = 0, end = 0;
                SendMessageW(hWnd, EM_GETSEL, (WPARAM)&start, (LPARAM)&end);
                
                BOOL hasDot = FALSE;
                for (int i = 0; i < len; ++i) {
                    if (buf[i] == '.' && (i < (int)start || i >= (int)end)) {
                        hasDot = TRUE;
                        break;
                    }
                }
                if (!hasDot) break;
            }
            MessageBeep(MB_OK);
            return 0;
        }
        case WM_PASTE:
            if (OpenClipboard(hWnd)) {
                HANDLE hData = GetClipboardData(CF_UNICODETEXT);
                bool valid = true;
                if (hData) {
                    const wchar_t* clipText = (const wchar_t*)GlobalLock(hData);
                    if (clipText) {
                        valid = IsValidFloatText(clipText);
                        GlobalUnlock(hData);
                    }
                }
                CloseClipboard();
                if (!valid) {
                    MessageBeep(MB_OK);
                    return 0;
                }
            }
            break;
        
        case WM_NCDESTROY:
            RemoveWindowSubclass(hWnd, FloatEditProc, uIdSubclass);
            break;
    }
    return DefSubclassProc(hWnd, uMsg, wParam, lParam);
}

[[nodiscard]] static bool GetEditDouble(HWND hEdit, double* outValue) {
    wchar_t buf[BUF_SIZE];
    int len = GetWindowTextW(hEdit, buf, (int)BUF_SIZE);
    if (len <= 0 || !IsValidFloatText(buf)) return false;
    
    wchar_t* end = nullptr;
    errno = 0;
    double value = wcstod(buf, &end);
    
    if (end == buf || errno == ERANGE) {
        return false;
    }
    
    if (*end != L'\0') return false;
    
    *outValue = value;
    return true;
}

static void ClickLeft() {
    INPUT btn[2] = {};
    btn[0].type = INPUT_MOUSE; btn[0].mi.dwFlags = MOUSEEVENTF_LEFTDOWN;
    btn[1].type = INPUT_MOUSE; btn[1].mi.dwFlags = MOUSEEVENTF_LEFTUP;
    SendInput(2, btn, sizeof(INPUT));
}

static DWORD WINAPI InputThread(LPVOID lpParam) {
    DWORD interval = (DWORD)(uintptr_t)lpParam;
    
    while (g_isClicking) {
        ClickLeft();
        if (interval > 0) {
            Sleep(interval);
        }
    }
    return 0;
}

static void StopClicking() {
    g_isClicking = false;
    if (g_hThread != nullptr) {
        WaitForSingleObject(g_hThread, INFINITE);
        CloseHandle(g_hThread);
        g_hThread = nullptr;
    }
}

static LRESULT CALLBACK WndProc(HWND hWnd, UINT message, WPARAM wParam, LPARAM lParam) {
    static HWND hEdit;
    
    static HFONT hUiFont = nullptr;
    
    switch (message) {
        case WM_CLOSE:
            StopClicking();
            UnregisterHotKey(hWnd, HOTKEY_ID);
            DestroyWindow(hWnd);
            break;
        case WM_DESTROY:
            if (hUiFont) DeleteObject(hUiFont);
            PostQuitMessage(0);
            break;
        case WM_CREATE:
            HINSTANCE hInstance = GetModuleHandle(nullptr);
            
            if (!RegisterHotKey(hWnd, HOTKEY_ID, MOD_CONTROL, VK_F3)) {
                MessageBoxW(nullptr, L"Hotkey Registration Failed!", L"Error", MB_ICONEXCLAMATION | MB_OK);
            }
            HWND hLabel = CreateWindowExW(0, L"STATIC", L"Click",
                WS_CHILD | WS_VISIBLE | SS_LEFT, 20, 20, 40, 20, hWnd, nullptr, hInstance, nullptr);
            hEdit = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"0",
                WS_CHILD | WS_VISIBLE | ES_RIGHT, 60, 20, 80, 20, hWnd, (HMENU)(UINT_PTR)EDIT_ID, hInstance, nullptr);
            HWND hLabel2 = CreateWindowExW(0, L"STATIC", L"times per second",
                WS_CHILD | WS_VISIBLE | SS_LEFT, 140, 20, 120, 20, hWnd, nullptr, hInstance, nullptr);
            HWND hLabel3 = CreateWindowExW(0, L"STATIC", L"Hotkey: Ctrl + F3",
                WS_CHILD | WS_VISIBLE | SS_LEFT, 90, 60, 100, 20, hWnd, nullptr, hInstance, nullptr);
            
            NONCLIENTMETRICS ncm = {};
            ncm.cbSize = sizeof(ncm);
            
            if (SystemParametersInfo(SPI_GETNONCLIENTMETRICS, sizeof(ncm), &ncm, 0)) {
                hUiFont = CreateFontIndirect(&ncm.lfMessageFont);
            }
            
            if (hUiFont) {
                SendMessage(hLabel, WM_SETFONT, (WPARAM)hUiFont, TRUE);
                SendMessage(hLabel2, WM_SETFONT, (WPARAM)hUiFont, TRUE);
                SendMessage(hLabel3, WM_SETFONT, (WPARAM)hUiFont, TRUE);
                SendMessage(hEdit, WM_SETFONT, (WPARAM)hUiFont, TRUE);
            }
            
            SetWindowSubclass(hEdit, FloatEditProc, 1, 0);
            break;
        
        case WM_HOTKEY:
            switch (wParam) {
                case HOTKEY_ID:
                    if (!g_isClicking) {
                        double clicksPerSecond = 0.0;
                        if (!GetEditDouble(hEdit, &clicksPerSecond) || clicksPerSecond <= 0.0 || clicksPerSecond > MAX_CPS) {
                            MessageBoxW(nullptr, L"Invalid Input! Enter a CPS value between 0 and 1000.", L"Error", MB_ICONEXCLAMATION | MB_OK);
                            break;
                        }
                        DWORD interval = (DWORD)(1000.0 / clicksPerSecond);
                        g_isClicking = true;
                        g_hThread = CreateThread(nullptr, 0, InputThread, (LPVOID)(uintptr_t)interval, 0, nullptr);
                    } else {
                        StopClicking();
                    }
                    break;
            }
            break;
        
        default:
            return DefWindowProc(hWnd, message, wParam, lParam);
    }
    return 0;
}

int WINAPI wWinMain(HINSTANCE hInstance, HINSTANCE, LPWSTR, int nShowCmd) {
    const wchar_t szClassName[] = L"Autoclick";
    
    HWND hWnd = FindWindowW(szClassName, L"Autoclick");
    if (hWnd != nullptr) {
        SetForegroundWindow(hWnd);
        return 0;
    }
    
    MSG msg;
    WNDCLASSEXW wc = {};
    
    wc.cbSize = sizeof(WNDCLASSEX);
    wc.style = 0;
    wc.lpfnWndProc = WndProc;
    wc.cbClsExtra = 0;
    wc.cbWndExtra = 0;
    wc.hbrBackground = (HBRUSH)(COLOR_WINDOW + 1);
    wc.hInstance = hInstance;
    wc.hIcon = LoadIcon(nullptr, IDI_APPLICATION);
    wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
    wc.lpszMenuName = nullptr;
    wc.lpszClassName = szClassName;
    wc.hIconSm = LoadIcon(nullptr, IDI_APPLICATION);
    
    if (!RegisterClassExW(&wc)) {
        MessageBoxW(nullptr, L"Window Registration Failed!", L"Error", MB_ICONEXCLAMATION | MB_OK);
        return 1;
    }
    
    hWnd = CreateWindowExW(WS_EX_CLIENTEDGE, szClassName, L"Autoclick", WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX, CW_USEDEFAULT, CW_USEDEFAULT, 300, 160, nullptr, nullptr, hInstance, nullptr);
    
    if (hWnd == nullptr) {
        MessageBoxW(nullptr, L"Window Creation Failed!", L"Error", MB_ICONEXCLAMATION | MB_OK);
        return 1;
    }
    
    ShowWindow(hWnd, nShowCmd);
    UpdateWindow(hWnd);
    
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    return msg.wParam;
}
