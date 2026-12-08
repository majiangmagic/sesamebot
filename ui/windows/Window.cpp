#include <windows.h>
#include <windowsx.h>
#include <dwmapi.h>
#include <shellapi.h>
#include <shlobj.h>
#include <wrl.h>

#include <WebView2.h>

#include <string>

namespace
{
    using Microsoft::WRL::Callback;
    using Microsoft::WRL::ComPtr;

    ComPtr<ICoreWebView2Controller> controller;
    std::wstring origin;
    int exitCode = 0;

    // 窗口外壳（WebView 之外那一圈）的配色：跟随页面主题，避免浅色界面被深色描边
    constexpr COLORREF lightTop = RGB(255, 255, 255);
    constexpr COLORREF lightSide = RGB(246, 247, 250);
    constexpr COLORREF darkTop = RGB(36, 36, 36);
    constexpr COLORREF darkSide = RGB(26, 26, 26);
    HBRUSH topBrush = nullptr;
    HBRUSH sideBrush = nullptr;
    bool darkTheme = false;

    constexpr int sizingWidth = 5;
    constexpr int dragHeight = 13;

    int Scale(HWND hwnd, int pixels)
    {
        return MulDiv(pixels, GetDpiForWindow(hwnd), 96);
    }

    // 读取系统「应用使用浅色主题」设置，作为首帧的默认值
    bool SystemUsesDarkTheme()
    {
        HKEY key = nullptr;
        bool result = false;
        if (RegOpenKeyExW(HKEY_CURRENT_USER,
                          L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
                          0, KEY_READ, &key) == ERROR_SUCCESS)
        {
            DWORD value = 1;
            DWORD size = sizeof(value);
            DWORD type = 0;
            if (RegQueryValueExW(key, L"AppsUseLightTheme", nullptr, &type,
                                 reinterpret_cast<LPBYTE>(&value), &size) == ERROR_SUCCESS &&
                type == REG_DWORD)
            {
                result = (value == 0);
            }
            RegCloseKey(key);
        }
        return result;
    }

    void ApplyTheme(HWND hwnd, bool useDark)
    {
        darkTheme = useDark;
        if (topBrush)
        {
            DeleteObject(topBrush);
            topBrush = nullptr;
        }
        if (sideBrush)
        {
            DeleteObject(sideBrush);
            sideBrush = nullptr;
        }
        topBrush = CreateSolidBrush(useDark ? darkTop : lightTop);
        sideBrush = CreateSolidBrush(useDark ? darkSide : lightSide);

        if (controller)
        {
            ComPtr<ICoreWebView2Controller2> appearance;
            if (SUCCEEDED(controller.As(&appearance)))
            {
                const COLORREF color = useDark ? darkSide : lightSide;
                appearance->put_DefaultBackgroundColor(
                    {255, GetRValue(color), GetGValue(color), GetBValue(color)});
            }
        }
        if (hwnd && IsWindow(hwnd))
        {
            InvalidateRect(hwnd, nullptr, TRUE);
        }
    }

    void UpdateView(HWND hwnd)
    {
        if (!controller) return;
        RECT bounds{};
        GetClientRect(hwnd, &bounds);
        const LONG edge = IsZoomed(hwnd) ? 0 : Scale(hwnd, sizingWidth);
        bounds.left += edge;
        bounds.right -= edge;
        bounds.bottom -= edge;
        bounds.top += Scale(hwnd, dragHeight);
        controller->put_Bounds(bounds);
    }

    LRESULT HitTest(HWND hwnd, LPARAM point)
    {
        RECT rect{};
        GetWindowRect(hwnd, &rect);
        const int x = GET_X_LPARAM(point);
        const int y = GET_Y_LPARAM(point);
        const int edge = IsZoomed(hwnd) ? 0 : Scale(hwnd, sizingWidth);
        const bool top = y < rect.top + edge;
        const bool bottom = y >= rect.bottom - edge;
        if (x < rect.left + edge)
            return top ? HTTOPLEFT : bottom ? HTBOTTOMLEFT : HTLEFT;
        if (x >= rect.right - edge)
            return top ? HTTOPRIGHT : bottom ? HTBOTTOMRIGHT : HTRIGHT;
        if (top) return HTTOP;
        if (bottom) return HTBOTTOM;
        if (y < rect.top + Scale(hwnd, dragHeight)) return HTCAPTION;
        return HTCLIENT;
    }

    LRESULT CALLBACK WindowProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam)
    {
        switch (message)
        {
        case WM_NCCALCSIZE:
            if (wParam)
            {
                // A maximized overlapped window extends beyond the monitor work area.
                if (IsZoomed(hwnd))
                {
                    auto* sizing = reinterpret_cast<NCCALCSIZE_PARAMS*>(lParam);
                    MONITORINFO monitor{};
                    monitor.cbSize = sizeof(monitor);
                    if (GetMonitorInfoW(MonitorFromRect(&sizing->rgrc[0], MONITOR_DEFAULTTONEAREST),
                                        &monitor))
                        sizing->rgrc[0] = monitor.rcWork;
                }
                return 0;
            }
            break;
        case WM_NCPAINT:
            // WS_THICKFRAME 保留系统缩放行为，窗口外观由客户区绘制。
            return 0;
        case WM_NCACTIVATE:
            return DefWindowProcW(hwnd, message, wParam, -1);
        case WM_NCHITTEST:
            return HitTest(hwnd, lParam);
        case WM_ERASEBKGND:
        {
            // 只画窗口边框这一圈：顶部拖拽条一种颜色，左右与底部一种颜色
            HDC device = reinterpret_cast<HDC>(wParam);
            RECT client{};
            GetClientRect(hwnd, &client);
            if (topBrush && sideBrush)
            {
                const int top = Scale(hwnd, dragHeight);
                RECT head{client.left, client.top, client.right, client.top + top};
                RECT body{client.left, client.top + top, client.right, client.bottom};
                FillRect(device, &head, topBrush);
                FillRect(device, &body, sideBrush);
            }
            return 1;
        }
        case WM_NCLBUTTONDBLCLK:
            if (wParam == HTCAPTION)
            {
                ShowWindow(hwnd, IsZoomed(hwnd) ? SW_RESTORE : SW_MAXIMIZE);
                return 0;
            }
            break;
        case WM_SIZE:
            if (wParam != SIZE_MINIMIZED) UpdateView(hwnd);
            return 0;
        case WM_MOVE:
            if (controller) controller->NotifyParentWindowPositionChanged();
            break;
        case WM_DPICHANGED:
        {
            const auto* suggested = reinterpret_cast<const RECT*>(lParam);
            SetWindowPos(hwnd, nullptr, suggested->left, suggested->top,
                         suggested->right - suggested->left, suggested->bottom - suggested->top,
                         SWP_NOZORDER | SWP_NOACTIVATE);
            UpdateView(hwnd);
            return 0;
        }
        case WM_GETMINMAXINFO:
        {
            auto* limits = reinterpret_cast<MINMAXINFO*>(lParam);
            limits->ptMinTrackSize = {Scale(hwnd, 390), Scale(hwnd, 300)};
            break;
        }
        case WM_DESTROY:
            if (controller)
            {
                controller->Close();
                controller.Reset();
            }
            if (topBrush)
            {
                DeleteObject(topBrush);
                topBrush = nullptr;
            }
            if (sideBrush)
            {
                DeleteObject(sideBrush);
                sideBrush = nullptr;
            }
            PostQuitMessage(exitCode);
            return 0;
        }
        return DefWindowProcW(hwnd, message, wParam, lParam);
    }

    void Fail(HWND hwnd)
    {
        exitCode = 1;
        PostMessageW(hwnd, WM_CLOSE, 0, 0);
    }

    bool IsConsoleUrl(const std::wstring& uri)
    {
        return uri == origin || uri.compare(0, origin.size() + 1, origin + L"/") == 0;
    }

    void SetUpWebView(HWND hwnd)
    {
        PWSTR appData = nullptr;
        if (FAILED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &appData)))
        {
            Fail(hwnd);
            return;
        }
        const std::wstring profile = std::wstring(appData) + L"\\SesameBot\\ConsoleWebView";
        CoTaskMemFree(appData);

        const HRESULT started = CreateCoreWebView2EnvironmentWithOptions(nullptr, profile.c_str(),
            nullptr, Callback<ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler>(
                [hwnd](HRESULT status, ICoreWebView2Environment* environment) -> HRESULT {
                    if (!IsWindow(hwnd)) return S_OK;
                    if (FAILED(status) || !environment)
                    {
                        Fail(hwnd);
                        return S_OK;
                    }
                    const HRESULT creating = environment->CreateCoreWebView2Controller(hwnd,
                        Callback<ICoreWebView2CreateCoreWebView2ControllerCompletedHandler>(
                            [hwnd](HRESULT result, ICoreWebView2Controller* view) -> HRESULT {
                                if (!IsWindow(hwnd)) return S_OK;
                                ComPtr<ICoreWebView2> browser;
                                if (FAILED(result) || !view || FAILED(view->get_CoreWebView2(&browser)))
                                {
                                    Fail(hwnd);
                                    return S_OK;
                                }
                                controller = view;
                                ApplyTheme(hwnd, darkTheme);
                                UpdateView(hwnd);
                                EventRegistrationToken token{};
                                browser->add_NavigationStarting(
                                    Callback<ICoreWebView2NavigationStartingEventHandler>(
                                        [](ICoreWebView2*, ICoreWebView2NavigationStartingEventArgs* args) {
                                            PWSTR uri = nullptr;
                                            if (FAILED(args->get_Uri(&uri)) || !uri)
                                                return args->put_Cancel(TRUE);
                                            const bool allowed = IsConsoleUrl(uri);
                                            CoTaskMemFree(uri);
                                            return args->put_Cancel(!allowed);
                                        }).Get(), &token);
                                browser->add_NewWindowRequested(
                                    Callback<ICoreWebView2NewWindowRequestedEventHandler>(
                                        [](ICoreWebView2*, ICoreWebView2NewWindowRequestedEventArgs* args) {
                                            return args->put_Handled(TRUE);
                                        }).Get(), &token);
                                // 页面切换主题时同步窗口外壳颜色：{"type":"theme","dark":true}
                                browser->add_WebMessageReceived(
                                    Callback<ICoreWebView2WebMessageReceivedEventHandler>(
                                        [hwnd](ICoreWebView2*, ICoreWebView2WebMessageReceivedEventArgs* args) {
                                            PWSTR message = nullptr;
                                            if (FAILED(args->get_WebMessageAsJson(&message)) || !message)
                                                return S_OK;
                                            const std::wstring json(message);
                                            CoTaskMemFree(message);
                                            if (json.find(L"\"theme\"") != std::wstring::npos)
                                            {
                                                ApplyTheme(hwnd, json.find(L"\"dark\":true") !=
                                                                     std::wstring::npos);
                                            }
                                            return S_OK;
                                        }).Get(), &token);
                                if (FAILED(browser->Navigate((origin + L"/").c_str()))) Fail(hwnd);
                                return S_OK;
                            }).Get());
                    if (FAILED(creating)) Fail(hwnd);
                    return S_OK;
                }).Get());
        if (FAILED(started)) Fail(hwnd);
    }
}

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR, int show)
{
    int count = 0;
    auto* arguments = CommandLineToArgvW(GetCommandLineW(), &count);
    const std::wstring port = count == 2 ? arguments[1] : L"5100";
    LocalFree(arguments);
    if (count > 2 || port.empty() || port.size() > 5 ||
        port.find_first_not_of(L"0123456789") != std::wstring::npos ||
        std::stoi(port) < 1 || std::stoi(port) > 65535)
        return 1;
    origin = L"http://127.0.0.1:" + port;
    const std::wstring className = L"SesameBot.Console." + port;

    if (HWND existing = FindWindowW(className.c_str(), nullptr))
    {
        if (IsIconic(existing)) ShowWindow(existing, SW_RESTORE);
        SetForegroundWindow(existing);
        return 0;
    }
    if (FAILED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED))) return 1;

    // 先用系统主题初始化外壳配色，页面加载后由前端再校准
    ApplyTheme(nullptr, SystemUsesDarkTheme());

    WNDCLASSEXW windowClass{};
    windowClass.cbSize = sizeof(windowClass);
    windowClass.style = CS_DBLCLKS;
    windowClass.lpfnWndProc = WindowProc;
    windowClass.hInstance = instance;
    windowClass.hIcon = LoadIconW(instance, MAKEINTRESOURCEW(1));
    windowClass.hCursor = LoadCursorW(nullptr, MAKEINTRESOURCEW(32512));
    windowClass.hbrBackground = CreateSolidBrush(darkTheme ? darkSide : lightSide);
    windowClass.lpszClassName = className.c_str();
    RegisterClassExW(&windowClass);
    const int dpi = GetDpiForSystem();
    const DWORD style = WS_POPUP | WS_THICKFRAME;
    HWND hwnd = CreateWindowExW(WS_EX_APPWINDOW, className.c_str(), L"SesameBot 控制台", style,
                              CW_USEDEFAULT, CW_USEDEFAULT, MulDiv(1110, dpi, 96),
                              MulDiv(760, dpi, 96), nullptr, nullptr, instance, nullptr);
    if (hwnd)
    {
        const DWMNCRENDERINGPOLICY frame = DWMNCRP_DISABLED;
        DwmSetWindowAttribute(hwnd, DWMWA_NCRENDERING_POLICY, &frame, sizeof(frame));
        const COLORREF border = DWMWA_COLOR_NONE;
        DwmSetWindowAttribute(hwnd, DWMWA_BORDER_COLOR, &border, sizeof(border));
        ShowWindow(hwnd, show);
        SetUpWebView(hwnd);
        MSG message{};
        while (GetMessageW(&message, nullptr, 0, 0) > 0)
        {
            TranslateMessage(&message);
            DispatchMessageW(&message);
        }
    }
    UnregisterClassW(className.c_str(), instance);
    DeleteObject(windowClass.hbrBackground);
    CoUninitialize();
    return hwnd ? exitCode : 1;
}
