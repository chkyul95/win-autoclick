#define WINVER 0x0A00
#define _WIN32_WINNT 0x0A00

#include <windows.h>
#include <commctrl.h>
#include <timeapi.h>
#include <imm.h>

#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <errno.h>
#include <wchar.h>

enum : int {
    HOTKEY_ID = 1,
    EDIT_ID = 101,
    STATUS_ID = 102
};

constexpr size_t BUF_SIZE = 32;
constexpr double MIN_CPS = 0.1;
constexpr double MAX_CPS = 1'000.0;

typedef struct {
    double cps;
} ClickParams;

typedef struct {
    HWND hLabel;
    HWND hEdit;
    HWND hLabel2;
    HWND hLabel3;
    HWND hStatus;
    HFONT hUiFont;
} AppUiState;

static HANDLE g_hThread = nullptr;
static HANDLE g_hStopEvent = nullptr;
static volatile bool g_isClicking = false;

static bool IsValidFloatText(const wchar_t* text) {
    if (!text || *text == L'\0') return false;
    bool hasDot = false;
    bool hasDigit = false;
    for (const wchar_t* p = text; *p != L'\0'; ++p) {
        if (*p >= L'0' && *p <= L'9') {
            hasDigit = true;
        } else if (*p == L'.' && !hasDot) {
            hasDot = true;
        } else {
            return false;
        }
    }
    return hasDigit;
}

static bool CanPasteFloatText(HWND hEdit, const wchar_t* pasteText) {
    if (!pasteText) return false;
    
    while (*pasteText == L' ' || *pasteText == L'\t' || *pasteText == L'\r' || *pasteText == L'\n') {
        ++pasteText;
    }
    size_t pasteLen = wcslen(pasteText);
    while (pasteLen > 0) {
        wchar_t c = pasteText[pasteLen - 1];
        if (c == L' ' || c == L'\t' || c == L'\r' || c == L'\n') {
            --pasteLen;
        } else {
            break;
        }
    }
    if (pasteLen == 0) return false;
    
    wchar_t currentText[BUF_SIZE] = {};
    int currentLen = GetWindowTextW(hEdit, currentText, (int)BUF_SIZE);
    if (currentLen < 0) currentLen = 0;
    if (currentLen >= (int)BUF_SIZE) currentLen = (int)BUF_SIZE - 1;
    
    DWORD start = 0, end = 0;
    SendMessageW(hEdit, EM_GETSEL, (WPARAM)&start, (LPARAM)&end);
    if ((int)end > currentLen) end = (DWORD)currentLen;
    if (start > end) start = end;
    
    size_t selLen = (size_t)(end - start);
    if (selLen > (size_t)currentLen) return false;
    
    LRESULT limitRes = SendMessageW(hEdit, EM_GETLIMITTEXT, 0, 0);
    size_t maxAllowed = (limitRes > 0 && (size_t)limitRes < BUF_SIZE) ? (size_t)limitRes : (BUF_SIZE - 1);
    
    size_t resultLen = ((size_t)currentLen - selLen) + pasteLen;
    if (resultLen > maxAllowed) return false;
    
    size_t prefixLen = (size_t)start;
    size_t suffixLen = (size_t)currentLen - (size_t)end;
    
    wchar_t simulated[BUF_SIZE] = {};
    wmemcpy(simulated, currentText, prefixLen);
    wmemcpy(simulated + prefixLen, pasteText, pasteLen);
    wmemcpy(simulated + prefixLen + pasteLen, currentText + end, suffixLen);
    simulated[prefixLen + pasteLen + suffixLen] = L'\0';
    
    return IsValidFloatText(simulated);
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
            bool pasted = false;
            if (IsClipboardFormatAvailable(CF_UNICODETEXT) && OpenClipboard(hWnd)) {
                HANDLE hData = GetClipboardData(CF_UNICODETEXT);
                if (hData) {
                    const wchar_t* clipText = (const wchar_t*)GlobalLock(hData);
                    if (clipText) {
                        if (CanPasteFloatText(hWnd, clipText)) {
                            while (*clipText == L' ' || *clipText == L'\t' || *clipText == L'\r' || *clipText == L'\n') {
                                ++clipText;
                            }
                            size_t len = wcslen(clipText);
                            while (len > 0 && (clipText[len - 1] == L' ' || clipText[len - 1] == L'\t' ||
                                               clipText[len - 1] == L'\r' || clipText[len - 1] == L'\n')) {
                                --len;
                            }
                            LRESULT maxLen = SendMessageW(hWnd, EM_GETLIMITTEXT, 0, 0);
                            if (len < BUF_SIZE && (maxLen == 0 || len <= (size_t)maxLen)) {
                                wchar_t clean[BUF_SIZE] = {};
                                wmemcpy(clean, clipText, len);
                                clean[len] = L'\0';
                                SendMessageW(hWnd, EM_REPLACESEL, TRUE, (LPARAM)clean);
                                pasted = true;
                            }
                        }
                        GlobalUnlock(hData);
                    }
                }
                CloseClipboard();
            }
            if (!pasted) {
                MessageBeep(MB_OK);
            }
            return 0;
        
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
    ClickParams* params = (ClickParams*)lpParam;
    double cps = params->cps;
    HeapFree(GetProcessHeap(), 0, params);
    
    while ((GetAsyncKeyState(VK_CONTROL) & 0x8000) != 0) {
        if (WaitForSingleObject(g_hStopEvent, 10) == WAIT_OBJECT_0) {
            return 0;
        }
    }
    
    bool usedTimePeriod = false;
    HANDLE hTimer = CreateWaitableTimerExW(nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS);
    if (!hTimer) {
        hTimer = CreateWaitableTimerW(nullptr, FALSE, nullptr);
        if (timeBeginPeriod(1) == TIMERR_NOERROR) {
            usedTimePeriod = true;
        }
    }
    
    LARGE_INTEGER freq, now;
    QueryPerformanceFrequency(&freq);
    QueryPerformanceCounter(&now);
    
    double ticksPerClick = (double)freq.QuadPart / cps;
    double nextTick = (double)now.QuadPart;
    
    HANDLE waitHandles[2] = {g_hStopEvent, hTimer};
    
    while (WaitForSingleObject(g_hStopEvent, 0) == WAIT_TIMEOUT) {
        ClickLeft();
        
        nextTick += ticksPerClick;
        QueryPerformanceCounter(&now);
        double remainingTicks = nextTick - (double)now.QuadPart;
        
        if (remainingTicks < -ticksPerClick) {
            nextTick = (double)now.QuadPart;
            remainingTicks = 0.0;
        }
        
        if (remainingTicks > 0.0 && hTimer) {
            LONGLONG sleep100ns = (LONGLONG)(remainingTicks * 10'000'000.0 / (double)freq.QuadPart);
            if (sleep100ns >= 5000) {
                LARGE_INTEGER dueTime;
                dueTime.QuadPart = -sleep100ns;
                SetWaitableTimer(hTimer, &dueTime, 0, nullptr, nullptr, FALSE);
                DWORD waitRes = WaitForMultipleObjects(2, waitHandles, FALSE, INFINITE);
                if (waitRes == WAIT_OBJECT_0) break;
            } else {
                while (WaitForSingleObject(g_hStopEvent, 0) == WAIT_TIMEOUT) {
                    QueryPerformanceCounter(&now);
                    if ((double)now.QuadPart >= nextTick) break;
                    YieldProcessor();
                }
            }
        }
    }
    
    if (hTimer) CloseHandle(hTimer);
    if (usedTimePeriod) timeEndPeriod(1);
    return 0;
}

static void StopClicking(HWND hEdit, HWND hStatus) {
    if (!g_isClicking) return;
    
    if (g_hStopEvent) {
        SetEvent(g_hStopEvent);
    }
    if (g_hThread) {
        WaitForSingleObject(g_hThread, INFINITE);
        CloseHandle(g_hThread);
        g_hThread = nullptr;
    }
    g_isClicking = false;
    
    if (hEdit) EnableWindow(hEdit, TRUE);
    if (hStatus) SetWindowTextW(hStatus, L"Status: Stopped");
}

static int ScaleDpi(int val, UINT dpi) {
    return MulDiv(val, (int)dpi, 96);
}

static void UpdateLayoutForDpi(UINT dpi, AppUiState* ui) {
    if (ui->hUiFont) {
        DeleteObject(ui->hUiFont);
        ui->hUiFont = nullptr;
    }
    NONCLIENTMETRICSW ncm = {};
    ncm.cbSize = sizeof(ncm);
    if (SystemParametersInfoForDpi(SPI_GETNONCLIENTMETRICS, sizeof(ncm), &ncm, 0, dpi)) {
        ui->hUiFont = CreateFontIndirectW(&ncm.lfMessageFont);
    }
    
    HWND controls[] = {ui->hLabel, ui->hEdit, ui->hLabel2, ui->hLabel3, ui->hStatus};
    if (ui->hUiFont) {
        for (size_t i = 0; i < sizeof(controls) / sizeof(controls[0]); ++i) {
            if (controls[i]) SendMessageW(controls[i], WM_SETFONT, (WPARAM)ui->hUiFont, TRUE);
        }
    }
    
    SetWindowPos(ui->hLabel, nullptr, ScaleDpi(20, dpi), ScaleDpi(22, dpi), ScaleDpi(35, dpi), ScaleDpi(20, dpi), SWP_NOZORDER | SWP_NOACTIVATE);
    SetWindowPos(ui->hEdit,  nullptr, ScaleDpi(60, dpi), ScaleDpi(20, dpi), ScaleDpi(75, dpi), ScaleDpi(22, dpi), SWP_NOZORDER | SWP_NOACTIVATE);
    SetWindowPos(ui->hLabel2,nullptr, ScaleDpi(145, dpi),ScaleDpi(22, dpi), ScaleDpi(120, dpi),ScaleDpi(20, dpi), SWP_NOZORDER | SWP_NOACTIVATE);
    SetWindowPos(ui->hLabel3,nullptr, ScaleDpi(20, dpi), ScaleDpi(55, dpi), ScaleDpi(245, dpi),ScaleDpi(20, dpi), SWP_NOZORDER | SWP_NOACTIVATE);
    SetWindowPos(ui->hStatus,nullptr, ScaleDpi(20, dpi), ScaleDpi(80, dpi), ScaleDpi(245, dpi),ScaleDpi(20, dpi), SWP_NOZORDER | SWP_NOACTIVATE);
}

static LRESULT CALLBACK WndProc(HWND hWnd, UINT message, WPARAM wParam, LPARAM lParam) {
    AppUiState* ui = (AppUiState*)GetWindowLongPtrW(hWnd, GWLP_USERDATA);
    
    switch (message) {
        case WM_CLOSE:
            if (ui) StopClicking(ui->hEdit, ui->hStatus);
            DestroyWindow(hWnd);
            break;
            
        case WM_DESTROY:
            UnregisterHotKey(hWnd, HOTKEY_ID);
            if (g_hStopEvent) {
                CloseHandle(g_hStopEvent);
                g_hStopEvent = nullptr;
            }
            if (ui) {
                if (ui->hUiFont) DeleteObject(ui->hUiFont);
                HeapFree(GetProcessHeap(), 0, ui);
                SetWindowLongPtrW(hWnd, GWLP_USERDATA, 0);
            }
            PostQuitMessage(0);
            break;
            
        case WM_CTLCOLORSTATIC:
            HDC hdc = (HDC)wParam;
            SetBkMode(hdc, TRANSPARENT);
            return (LRESULT)GetSysColorBrush(COLOR_WINDOW);
        case WM_CREATE:
            ui = (AppUiState*)HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(AppUiState));
            if (!ui) return -1;
            SetWindowLongPtrW(hWnd, GWLP_USERDATA, (LONG_PTR)ui);
            
            g_hStopEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
            if (!g_hStopEvent) {
                MessageBoxW(hWnd, L"Failed to create stop event!", L"Error", MB_ICONERROR | MB_OK);
                return -1;
            }
            
            UINT dpi = GetDpiForWindow(hWnd);
            if (dpi == 0) dpi = 96;
            HINSTANCE hInstance = GetModuleHandleW(nullptr);
            
            if (!RegisterHotKey(hWnd, HOTKEY_ID, MOD_CONTROL | MOD_NOREPEAT, VK_F3)) {
                MessageBoxW(hWnd, L"Hotkey Registration Failed!", L"Warning", MB_ICONWARNING | MB_OK);
            }
            ui->hLabel = CreateWindowExW(0, L"STATIC", L"Click",
                WS_CHILD | WS_VISIBLE | SS_LEFT,
                ScaleDpi(20, dpi), ScaleDpi(22, dpi), ScaleDpi(35, dpi), ScaleDpi(20, dpi),
                hWnd, nullptr, hInstance, nullptr);
            ui->hEdit = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"10",
                WS_CHILD | WS_VISIBLE | ES_RIGHT,
                ScaleDpi(60, dpi), ScaleDpi(20, dpi), ScaleDpi(75, dpi), ScaleDpi(22, dpi),
                hWnd, (HMENU)(UINT_PTR)EDIT_ID, hInstance, nullptr);
            ui->hLabel2 = CreateWindowExW(0, L"STATIC", L"times per second",
                WS_CHILD | WS_VISIBLE | SS_LEFT,
                ScaleDpi(145, dpi), ScaleDpi(22, dpi), ScaleDpi(120, dpi), ScaleDpi(20, dpi),
                hWnd, nullptr, hInstance, nullptr);
            ui->hLabel3 = CreateWindowExW(0, L"STATIC", L"Hotkey: Ctrl + F3",
                WS_CHILD | WS_VISIBLE | SS_CENTER,
                ScaleDpi(20, dpi), ScaleDpi(55, dpi), ScaleDpi(245, dpi), ScaleDpi(20, dpi),
                hWnd, nullptr, hInstance, nullptr);
            ui->hStatus = CreateWindowExW(0, L"STATIC", L"Status: Stopped",
                WS_CHILD | WS_VISIBLE | SS_CENTER,
                ScaleDpi(20, dpi), ScaleDpi(80, dpi), ScaleDpi(245, dpi), ScaleDpi(20, dpi),
                hWnd, (HMENU)(UINT_PTR)STATUS_ID, hInstance, nullptr);
            
            SendMessageW(ui->hEdit, EM_LIMITTEXT, 12, 0);
            SetWindowSubclass(ui->hEdit, FloatEditProc, 1, 0);
            
            UpdateLayoutForDpi(dpi, ui);
            
            RECT rc = {0, 0, ScaleDpi(280, dpi), ScaleDpi(125, dpi)};
            DWORD style = (DWORD)GetWindowLongPtrW(hWnd, GWL_STYLE);
            DWORD exStyle = (DWORD)GetWindowLongPtrW(hWnd, GWL_EXSTYLE);
            AdjustWindowRectExForDpi(&rc, style, FALSE, exStyle, dpi);
            SetWindowPos(hWnd, nullptr, 0, 0, rc.right - rc.left, rc.bottom - rc.top, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
            
            ImmAssociateContext(ui->hEdit, nullptr);
            break;
        
        case WM_DPICHANGED:
            if (ui) {
                UINT newDpi = HIWORD(wParam);
                RECT* prcNewWindow = (RECT*)lParam;
                SetWindowPos(hWnd, nullptr,
                    prcNewWindow->left, prcNewWindow->top,
                    prcNewWindow->right - prcNewWindow->left,
                    prcNewWindow->bottom - prcNewWindow->top,
                    SWP_NOZORDER | SWP_NOACTIVATE);
                UpdateLayoutForDpi(newDpi, ui);
            }
            break;
        
        case WM_HOTKEY:
            if (wParam == HOTKEY_ID) {
                if (!g_isClicking) {
                    double clicksPerSecond = 0.0;
                    if (!GetEditDouble(ui->hEdit, &clicksPerSecond) || !(clicksPerSecond >= MIN_CPS && clicksPerSecond <= MAX_CPS)) {
                        MessageBoxW(hWnd, L"Enter a valid CPS value between 0.1 and 1000.", L"Invalid Input", MB_ICONEXCLAMATION | MB_OK);
                        break;
                    }
                    
                    ClickParams* params = (ClickParams*)HeapAlloc(GetProcessHeap(), 0, sizeof(ClickParams));
                    if (!params) break;
                    params->cps = clicksPerSecond;
                    
                    ResetEvent(g_hStopEvent);
                    g_hThread = CreateThread(nullptr, 0, InputThread, params, 0, nullptr);
                    if (g_hThread == nullptr) {
                        HeapFree(GetProcessHeap(), 0, params);
                        MessageBoxW(hWnd, L"Failed to start clicking thread!", L"Error", MB_ICONERROR | MB_OK);
                        break;
                    }
                    
                    g_isClicking = true;
                    EnableWindow(ui->hEdit, FALSE);
                    SetWindowTextW(ui->hStatus, L"Status: Running...");
                } else {
                    StopClicking(ui->hEdit, ui->hStatus);
                }
            }
            break;
        
        default:
            return DefWindowProcW(hWnd, message, wParam, lParam);
    }
    return 0;
}

int WINAPI wWinMain(HINSTANCE hInstance, HINSTANCE, LPWSTR, int nShowCmd) {
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    
    const wchar_t szClassName[] = L"Autoclick";
    
    HANDLE hMutex = CreateMutexW(nullptr, TRUE, L"Local\\AutoclickSingleInstanceMutex");
    if (GetLastError() == ERROR_ALREADY_EXISTS) {
        HWND hExisting = FindWindowW(szClassName, nullptr);
        if (hExisting) {
            if (IsIconic(hExisting)) ShowWindow(hExisting, SW_RESTORE);
            SetForegroundWindow(hExisting);
        }
        if (hMutex) CloseHandle(hMutex);
        return 0;
    }
    
    INITCOMMONCONTROLSEX icex = {sizeof(icex), ICC_STANDARD_CLASSES};
    InitCommonControlsEx(&icex);
    
    MSG msg;
    WNDCLASSEXW wc = {};
    
    wc.cbSize = sizeof(WNDCLASSEXW);
    wc.style = 0;
    wc.lpfnWndProc = WndProc;
    wc.cbClsExtra = 0;
    wc.cbWndExtra = 0;
    wc.hbrBackground = (HBRUSH)(COLOR_WINDOW + 1);
    wc.hInstance = hInstance;
    wc.hIcon = LoadIconW(nullptr, IDI_APPLICATION);
    wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
    wc.lpszMenuName = nullptr;
    wc.lpszClassName = szClassName;
    wc.hIconSm = LoadIconW(nullptr, IDI_APPLICATION);
    
    if (!RegisterClassExW(&wc)) {
        MessageBoxW(nullptr, L"Window Registration Failed!", L"Error", MB_ICONERROR | MB_OK);
        if (hMutex) CloseHandle(hMutex);
        return 1;
    }
    
    DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX;
    RECT rc = {0, 0, 280, 125};
    AdjustWindowRectEx(&rc, style, FALSE, 0);
    
    HWND hWnd = CreateWindowExW(
        0, szClassName, L"Autoclick", style,
        CW_USEDEFAULT, CW_USEDEFAULT,
        rc.right - rc.left, rc.bottom - rc.top,
        nullptr, nullptr, hInstance, nullptr
    );
    
    if (hWnd == nullptr) {
        MessageBoxW(hWnd, L"Window Creation Failed!", L"Error", MB_ICONERROR | MB_OK);
        if (hMutex) CloseHandle(hMutex);
        return 1;
    }
    
    ShowWindow(hWnd, nShowCmd);
    UpdateWindow(hWnd);
    
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    if (hMutex) CloseHandle(hMutex);
    return (int)msg.wParam;
}
