#include "MonitorManager.h"
#include "Log.h"
#include "SettingsWindow.h"
#include "VideoEngine.h"
#include "WallpaperWindow.h"

#include <commdlg.h>
#include <gdiplus.h>
#include <shellapi.h>

#include <algorithm>

// تعريف المنشئ هنا (حيث النوع الكامل مرئي) يمنع المترجم من توليد مسار تنظيف الاستثناءات داخل main.cpp
MonitorManager::MonitorManager() = default;

MonitorManager::~MonitorManager()
{
    Shutdown();
}

bool MonitorManager::ApplySettings(const AppSettings& newSettings, bool persist, std::wstring* error)
{
    if (error)
    {
        error->clear();
    }

    auto fail = [this, error](const std::wstring& message)
    {
        LwLog(L"ApplySettings: %s", message.c_str());
        if (error)
        {
            *error = message;
        }
        else
        {
            MessageBoxW(m_controllerHwnd, message.c_str(), L"LiveWallpaperMVP", MB_OK | MB_ICONERROR);
        }
        return false;
    };

    if (newSettings.useVideoMode && newSettings.videoPath.empty())
    {
        return fail(L"Choose a video file before enabling video mode.");
    }
    if (newSettings.useVideoMode && GetFileAttributesW(newSettings.videoPath.c_str()) == INVALID_FILE_ATTRIBUTES)
    {
        return fail(L"The selected video file does not exist or cannot be accessed.");
    }

    const AppSettings previous = m_settings;
    const bool rebuild = previous.videoPath != newSettings.videoPath ||
        previous.displayMode != newSettings.displayMode ||
        previous.useVideoMode != newSettings.useVideoMode ||
        previous.perMonitorVideos != newSettings.perMonitorVideos;

    m_settings = newSettings;
    if (rebuild && !RebuildWallpapers())
    {
        m_settings = previous;
        if (!RebuildWallpapers())
        {
            return fail(L"Could not apply the new settings, and restoring the previous wallpaper also failed.");
        }
        return fail(L"Could not rebuild the wallpaper windows. The previous settings were restored.");
    }

    if (!rebuild)
    {
        if (m_sharedVideoEngine)
        {
            m_sharedVideoEngine->SetMuted(newSettings.muted);
        }
        for (auto& engine : m_perMonitorEngines)
        {
            if (engine)
            {
                engine->SetMuted(newSettings.muted);
            }
        }
    }

    if (persist && !m_settingsManager.Save(newSettings))
    {
        m_settings = previous;
        if (rebuild)
        {
            if (!RebuildWallpapers())
            {
                return fail(L"Could not write settings.json, and restoring the previous wallpaper also failed.");
            }
        }
        else
        {
            if (m_sharedVideoEngine)
            {
                m_sharedVideoEngine->SetMuted(previous.muted);
            }
            for (auto& engine : m_perMonitorEngines)
            {
                if (engine)
                {
                    engine->SetMuted(previous.muted);
                }
            }
        }
        const bool settingsRestored = m_settingsManager.Save(previous);
        return fail(settingsRestored
            ? L"Could not write the new settings.json. Previous runtime and file settings were restored."
            : L"Could not write the new settings.json or restore the previous settings file.");
    }

    return true;
}

void MonitorManager::OpenSettings()
{
    if (m_settingsWindow && m_settingsWindow->GetHwnd() && IsWindow(m_settingsWindow->GetHwnd()))
    {
        m_settingsWindow->Show();
        return;
    }

    std::vector<SettingsMonitorInfo> displays;
    displays.reserve(m_monitors.size());
    for (const auto& monitor : m_monitors)
    {
        displays.push_back({
            monitor.deviceName,
            monitor.bounds.right - monitor.bounds.left,
            monitor.bounds.bottom - monitor.bounds.top,
            monitor.isPrimary
        });
    }

    m_settingsWindow = std::make_unique<SettingsWindow>(
        m_hInstance,
        m_controllerHwnd,
        m_settings,
        displays,
        [this](const AppSettings& settings, bool persist, std::wstring& error)
        {
            return ApplySettings(settings, persist, &error);
        },
        [this]() { return ToggleWallpaperPause(); }
    );
    if (!m_settingsWindow->Show())
    {
        LwLog(L"OpenSettings: failed to create the settings window");
    }
}

bool MonitorManager::ToggleWallpaperPause()
{
    m_userPaused = !m_userPaused;
    ApplyPerformancePauseState(m_performanceManager.ShouldPause(m_settings));
    return m_userPaused;
}

bool MonitorManager::Initialize(HINSTANCE hInstance)
{
    m_hInstance = hInstance;
    m_cleanedUp = false;

    LwLog(L"MonitorManager::Initialize: initializing");

    // حفظ خلفية سطح المكتب الأصلية قبل التعديل لاستعادتها عند الإغلاق
    SystemParametersInfoW(SPI_GETDESKWALLPAPER, MAX_PATH, m_originalWallpaper, 0);

    // 1. تحميل إعدادات settings.json بجانب ملف الـ exe
    m_settingsManager.Load(m_settings);

    // 2. تهيئة GDI+ لمرة واحدة على مستوى التطبيق (لدعم نمط الدائرة والبديل الاحتياطي)
    Gdiplus::GdiplusStartupInput gdiplusStartupInput;
    if (Gdiplus::GdiplusStartup(&m_gdiplusToken, &gdiplusStartupInput, nullptr) != Gdiplus::Ok)
    {
        LwLog(L"MonitorManager::Initialize: GdiplusStartup failed");
        MessageBoxW(nullptr, L"GDI+ initialization failed.", L"Initialization Error", MB_OK | MB_ICONERROR);
        return false;
    }
    m_gdiplusStarted = true;

    // 3. تهيئة مصنع Direct2D لمرة واحدة لجميع الشاشات
    if (FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, m_d2dFactory.GetAddressOf())))
    {
        LwLog(L"MonitorManager::Initialize: D2D1CreateFactory failed");
        MessageBoxW(nullptr, L"Direct2D initialization failed.", L"Initialization Error", MB_OK | MB_ICONERROR);
        Shutdown();
        return false;
    }

    // 4. تسجيل رسالة TaskbarCreated لاكتشاف إعادة تشغيل explorer.exe
    m_wmTaskbarCreated = RegisterWindowMessageW(L"TaskbarCreated");

    // 5. إنشاء نافذة التحكم العليا المخفية
    if (!CreateControllerWindow(hInstance))
    {
        LwLog(L"MonitorManager::Initialize: failed to create controller window, error=%lu", GetLastError());
        MessageBoxW(nullptr, L"Failed to create the controller window.", L"Initialization Error", MB_OK | MB_ICONERROR);
        Shutdown();
        return false;
    }

    // 6. تهيئة مراقب الأداء (قفل الشاشة، ملء الشاشة، البطارية، الخمول)
    m_performanceManager.Initialize(m_controllerHwnd);

    // 7. إيجاد طبقة سطح المكتب وإنشاء نوافذ الشاشات
    if (!FindWorkerW())
    {
        LwLog(L"MonitorManager::Initialize: FindWorkerW failed");
        MessageBoxW(
            nullptr,
            L"Could not find the WorkerW/Progman window behind the desktop.\nMake sure Windows Explorer (explorer.exe) is running.",
            L"Desktop Integration Error",
            MB_OK | MB_ICONERROR
        );
        Shutdown();
        return false;
    }

    if (!RebuildWallpapers())
    {
        LwLog(L"MonitorManager::Initialize: RebuildWallpapers failed");
        MessageBoxW(nullptr, L"Failed to create wallpaper windows for the displays.\nSee LiveWallpaperMVP.log next to the application.", L"Window Error", MB_OK | MB_ICONERROR);
        Shutdown();
        return false;
    }

    // تسجيل اختصار الخروج العالمي (Ctrl + Alt + Q) وإضافة أيقونة شريط النظام
    m_hotKeyRegistered = (RegisterHotKey(m_controllerHwnd, HOTKEY_EXIT_ID, MOD_CONTROL | MOD_ALT, 'Q') != FALSE);
    AddTrayIcon();

    m_running = true;
    LwLog(L"MonitorManager::Initialize: completed successfully (displays=%zu, raised=%d)", m_windows.size(), m_raisedDesktop ? 1 : 0);
    return true;
}

bool MonitorManager::CreateControllerWindow(HINSTANCE hInstance)
{
    WNDCLASSEXW wc = {};
    wc.cbSize = sizeof(WNDCLASSEXW);
    wc.lpfnWndProc = MonitorManager::ControllerWindowProc;
    wc.hInstance = hInstance;
    wc.lpszClassName = L"LiveWallpaperControllerClass";

    if (!RegisterClassExW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS)
    {
        return false;
    }

    // ملاحظة Win32 مهمة: نافذة تحكم عليا مخفية (وليست HWND_MESSAGE)
    // لأن رسائل البث مثل WM_DISPLAYCHANGE و TaskbarCreated لا تصل إلى نوافذ HWND_MESSAGE أو النوافذ الأبناء.
    m_controllerHwnd = CreateWindowExW(
        WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE,
        wc.lpszClassName,
        L"LiveWallpaperController",
        WS_POPUP,
        0, 0, 0, 0,
        nullptr,
        nullptr,
        hInstance,
        this
    );

    return m_controllerHwnd != nullptr;
}

void MonitorManager::DestroyControllerWindow()
{
    if (m_controllerHwnd && IsWindow(m_controllerHwnd))
    {
        if (m_hotKeyRegistered)
        {
            UnregisterHotKey(m_controllerHwnd, HOTKEY_EXIT_ID);
            m_hotKeyRegistered = false;
        }
        RemoveTrayIcon();
        m_performanceManager.Shutdown();
        DestroyWindow(m_controllerHwnd);
        m_controllerHwnd = nullptr;
    }
}

bool MonitorManager::FindWorkerW()
{
    m_workerW = nullptr;
    m_defView = nullptr;
    m_raisedDesktop = false;

    m_progman = FindWindowW(L"Progman", nullptr);
    if (!m_progman)
    {
        LwLog(L"FindWorkerW: Progman window not found (is explorer.exe running?)");
        return false;
    }

    // اكتشاف تخطيط سطح المكتب "المرتفع" في ويندوز 11 24H2+:
    // Progman أصبح بلا سطح إعادة توجيه (WS_EX_NOREDIRECTIONBITMAP)،
    // وSHELLDLL_DefView أصبح نافذة طبقة (layered) تابعة له مباشرة.
    const LONG_PTR progmanExStyle = GetWindowLongPtrW(m_progman, GWL_EXSTYLE);
    m_raisedDesktop = (progmanExStyle & WS_EX_NOREDIRECTIONBITMAP) != 0;

    if (m_raisedDesktop)
    {
        m_defView = FindWindowExW(m_progman, nullptr, L"SHELLDLL_DefView", nullptr);
        HWND shellWorker = nullptr;
        if (m_defView)
        {
            shellWorker = FindWindowExW(m_progman, m_defView, L"WorkerW", nullptr);
        }

        // إبقاء WorkerW الخاص بالنظام في أسفل ترتيب النوافذ حتى لا يغطي طبقتنا
        if (shellWorker)
        {
            SetWindowPos(
                shellWorker,
                HWND_BOTTOM,
                0, 0, 0, 0,
                SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_NOOWNERZORDER
            );
        }

        // في هذا التخطيط نُربط نوافذ الخلفية بـ Progman نفسها (أسفل DefView)
        m_workerW = m_progman;

        LwLog(
            L"FindWorkerW: Windows 11 24H2+ layout (Progman has no redirection surface) Progman=0x%p DefView=0x%p system WorkerW=0x%p",
            m_progman,
            m_defView,
            shellWorker
        );

        return true;
    }

    // ---------------- التخطيط الكلاسيكي (ويندوز 10 وويندوز 11 حتى 23H2) ----------------
    DWORD_PTR result = 0;
    SendMessageTimeoutW(m_progman, 0x052C, 0x0000000D, 0x00000001, SMTO_NORMAL, 1000, &result);

    HWND workerW = nullptr;
    EnumWindows([](HWND topHandle, LPARAM lParam) -> BOOL
    {
        HWND shellView = FindWindowExW(topHandle, nullptr, L"SHELLDLL_DefView", nullptr);
        if (shellView != nullptr)
        {
            HWND* outWorkerW = reinterpret_cast<HWND*>(lParam);
            *outWorkerW = FindWindowExW(nullptr, topHandle, L"WorkerW", nullptr);
            return FALSE;
        }
        return TRUE;
    }, reinterpret_cast<LPARAM>(&workerW));

    // خطة بديلة لتوافق Windows 11 24H2+
    if (!workerW)
    {
        workerW = FindWindowExW(m_progman, nullptr, L"WorkerW", nullptr);
    }

    m_workerW = workerW;
    LwLog(L"FindWorkerW: classic layout Progman=0x%p WorkerW=0x%p", m_progman, m_workerW);
    return m_workerW != nullptr;
}

void MonitorManager::EnumerateMonitors()
{
    m_monitors.clear();
    m_virtualBounds = {};

    EnumDisplayMonitors(
        nullptr,
        nullptr,
        [](HMONITOR hMonitor, HDC hdcMonitor, LPRECT lprcMonitor, LPARAM dwData) -> BOOL
        {
            UNREFERENCED_PARAMETER(hdcMonitor);
            UNREFERENCED_PARAMETER(lprcMonitor);

            auto* list = reinterpret_cast<std::vector<MonitorInfo>*>(dwData);
            MONITORINFOEXW mi = {};
            mi.cbSize = sizeof(MONITORINFOEXW);
            if (GetMonitorInfoW(hMonitor, &mi))
            {
                MonitorInfo info;
                info.handle = hMonitor;
                info.bounds = mi.rcMonitor;
                info.isPrimary = (mi.dwFlags & MONITORINFOF_PRIMARY) != 0;
                info.deviceName = mi.szDevice;
                list->push_back(std::move(info));
            }
            return TRUE;
        },
        reinterpret_cast<LPARAM>(&m_monitors)
    );

    if (m_monitors.empty())
    {
        MonitorInfo fallback;
        fallback.bounds = { 0, 0, GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN) };
        fallback.isPrimary = true;
        m_monitors.push_back(fallback);
    }

    // حساب المستطيل الافتراضي الجامع لجميع الشاشات (يُستخدم في وضع Span)
    m_virtualBounds = m_monitors[0].bounds;
    for (size_t i = 1; i < m_monitors.size(); ++i)
    {
        UnionRect(&m_virtualBounds, &m_virtualBounds, &m_monitors[i].bounds);
    }
}

void MonitorManager::DestroyWallpapers()
{
    for (auto& win : m_windows)
    {
        if (win)
        {
            win->Shutdown();
        }
    }
    m_windows.clear();

    if (m_sharedVideoEngine)
    {
        m_sharedVideoEngine->Shutdown();
        m_sharedVideoEngine.reset();
    }

    for (auto& eng : m_perMonitorEngines)
    {
        if (eng)
        {
            eng->Shutdown();
        }
    }
    m_perMonitorEngines.clear();
}

bool MonitorManager::RebuildWallpapers()
{
    DestroyWallpapers();

    if (!m_workerW || !IsWindow(m_workerW))
    {
        if (!FindWorkerW())
        {
            return false;
        }
    }

    EnumerateMonitors();

    bool wantVideo = m_settings.useVideoMode && !m_settings.videoPath.empty();

    // تجهيز محركات الفيديو وفق وضع الشاشات المختار
    if (wantVideo && (m_settings.displayMode == DisplayMode::Span || m_settings.displayMode == DisplayMode::Clone))
    {
        auto sharedEng = std::make_shared<VideoEngine>();
        if (sharedEng->Initialize(m_settings.videoPath, m_settings.muted))
        {
            sharedEng->SetPaused(m_isPausedByPerformance);
            m_sharedVideoEngine = std::move(sharedEng);
        }
    }

    bool anyCreated = false;
    for (size_t i = 0; i < m_monitors.size(); ++i)
    {
        std::shared_ptr<VideoEngine> windowEngine;
        if (wantVideo)
        {
            if (m_settings.displayMode == DisplayMode::PerMonitor)
            {
                std::wstring path = (i < m_settings.perMonitorVideos.size() && !m_settings.perMonitorVideos[i].empty())
                    ? m_settings.perMonitorVideos[i]
                    : m_settings.videoPath;

                auto perEng = std::make_shared<VideoEngine>();
                if (perEng->Initialize(path, m_settings.muted))
                {
                    perEng->SetPaused(m_isPausedByPerformance);
                    m_perMonitorEngines.push_back(perEng);
                    windowEngine = perEng;
                }
            }
            else
            {
                windowEngine = m_sharedVideoEngine;
            }
        }

        bool useVideoForWindow = wantVideo && (windowEngine != nullptr);

        auto window = std::make_unique<WallpaperWindow>();
        if (window->Initialize(
            m_hInstance,
            m_workerW,
            m_defView,
            m_raisedDesktop,
            m_d2dFactory.Get(),
            m_monitors[i].bounds,
            m_virtualBounds,
            m_settings.displayMode,
            useVideoForWindow,
            windowEngine))
        {
            m_windows.push_back(std::move(window));
            anyCreated = true;
        }
        else
        {
            LwLog(
                L"RebuildWallpapers: failed to create window for display %zu bounds=(%ld,%ld)-(%ld,%ld)",
                i,
                m_monitors[i].bounds.left,
                m_monitors[i].bounds.top,
                m_monitors[i].bounds.right,
                m_monitors[i].bounds.bottom
            );
        }
    }

    LwLog(L"RebuildWallpapers: created %zu windows for %zu displays", m_windows.size(), m_monitors.size());
    return anyCreated;
}

void MonitorManager::ApplyPerformancePauseState(bool shouldPause)
{
    const bool pause = shouldPause || m_userPaused;
    if (m_isPausedByPerformance == pause)
    {
        return;
    }

    m_isPausedByPerformance = pause;

    if (m_sharedVideoEngine)
    {
        m_sharedVideoEngine->SetPaused(shouldPause);
    }
    for (auto& eng : m_perMonitorEngines)
    {
        if (eng)
        {
            eng->SetPaused(shouldPause);
        }
    }
}

void MonitorManager::Tick(float deltaTime)
{
    if (!m_running)
    {
        return;
    }

    // تحديث فحوصات الأداء (Fullscreen / Battery / Idle / SessionLock)
    m_performanceManager.Update(m_settings);
    bool shouldPause = m_performanceManager.ShouldPause(m_settings);
    ApplyPerformancePauseState(shouldPause);

    if (shouldPause || m_userPaused)
    {
        return;
    }

    // فك تشفير وتحديث إطار الفيديو مرة واحدة فقط للمحرك المشترك (Span / Clone) أو لكل محرك مستقل
    if (m_sharedVideoEngine)
    {
        m_sharedVideoEngine->TickFrame();
    }
    for (auto& eng : m_perMonitorEngines)
    {
        if (eng)
        {
            eng->TickFrame();
        }
    }

    for (auto& win : m_windows)
    {
        if (win)
        {
            win->Update(deltaTime);
            win->Render();
        }
    }
}

void MonitorManager::AddTrayIcon()
{
    if (!m_controllerHwnd || m_trayIconAdded)
    {
        return;
    }

    NOTIFYICONDATAW nid = {};
    nid.cbSize = sizeof(NOTIFYICONDATAW);
    nid.hWnd = m_controllerHwnd;
    nid.uID = TRAY_ICON_ID;
    nid.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP;
    nid.uCallbackMessage = WM_TRAYICON;
    nid.hIcon = LoadIconW(nullptr, IDI_APPLICATION);
    wcscpy_s(nid.szTip, L"LiveWallpaperMVP - right-click for menu");

    if (Shell_NotifyIconW(NIM_ADD, &nid))
    {
        m_trayIconAdded = true;
    }
}

void MonitorManager::RemoveTrayIcon()
{
    if (!m_trayIconAdded || !m_controllerHwnd)
    {
        return;
    }

    NOTIFYICONDATAW nid = {};
    nid.cbSize = sizeof(NOTIFYICONDATAW);
    nid.hWnd = m_controllerHwnd;
    nid.uID = TRAY_ICON_ID;
    Shell_NotifyIconW(NIM_DELETE, &nid);
    m_trayIconAdded = false;
}

void MonitorManager::ShowTrayContextMenu()
{
    if (!m_controllerHwnd)
    {
        return;
    }

    const TrayMenuState state = {
        m_settings.useVideoMode,
        m_userPaused,
        m_settings.displayMode,
        m_settings.muted,
        m_settings.pauseOnFullscreen,
        m_settings.pauseOnBattery
    };
    HMENU hMenu = m_trayMenu.Create(state);
    if (!hMenu)
    {
        LwLog(L"ShowTrayContextMenu: CreatePopupMenu failed, error=%lu", GetLastError());
        return;
    }

    POINT pt = {};
    GetCursorPos(&pt);
    SetForegroundWindow(m_controllerHwnd);
    TrackPopupMenu(hMenu, TPM_RIGHTBUTTON | TPM_BOTTOMALIGN, pt.x, pt.y, 0, m_controllerHwnd, nullptr);
    PostMessageW(m_controllerHwnd, WM_NULL, 0, 0);
    DestroyMenu(hMenu);
}

bool MonitorManager::PromptForVideoFile(std::wstring& outPath) const
{
    wchar_t fileBuffer[MAX_PATH] = {};
    OPENFILENAMEW ofn = {};
    ofn.lStructSize = sizeof(OPENFILENAMEW);
    ofn.hwndOwner = m_controllerHwnd;
    ofn.lpstrFile = fileBuffer;
    ofn.nMaxFile = MAX_PATH;
    ofn.lpstrFilter = L"Video Files (*.mp4;*.wmv)\0*.mp4;*.wmv\0All Files (*.*)\0*.*\0";
    ofn.nFilterIndex = 1;
    ofn.Flags = OFN_PATHMUSTEXIST | OFN_FILEMUSTEXIST | OFN_NOCHANGEDIR;

    if (GetOpenFileNameW(&ofn))
    {
        outPath = fileBuffer;
        return true;
    }
    return false;
}

void MonitorManager::RestoreDesktopWallpaper()
{
    if (m_originalWallpaper[0] != L'\0')
    {
        SystemParametersInfoW(SPI_SETDESKWALLPAPER, 0, m_originalWallpaper, SPIF_SENDCHANGE);
    }

    if (m_workerW && IsWindow(m_workerW))
    {
        RedrawWindow(m_workerW, nullptr, nullptr, RDW_INVALIDATE | RDW_ERASE | RDW_ALLCHILDREN | RDW_UPDATENOW);
    }

    if (m_progman && IsWindow(m_progman))
    {
        RedrawWindow(m_progman, nullptr, nullptr, RDW_INVALIDATE | RDW_ERASE | RDW_ALLCHILDREN | RDW_UPDATENOW);
    }
}

void MonitorManager::Shutdown()
{
    if (m_cleanedUp)
    {
        return;
    }
    m_cleanedUp = true;
    m_running = false;

    if (m_settingsWindow && m_settingsWindow->GetHwnd())
    {
        DestroyWindow(m_settingsWindow->GetHwnd());
        m_settingsWindow.reset();
    }

    DestroyWallpapers();
    DestroyControllerWindow();
    m_d2dFactory.Reset();

    if (m_gdiplusStarted)
    {
        Gdiplus::GdiplusShutdown(m_gdiplusToken);
        m_gdiplusStarted = false;
    }

    RestoreDesktopWallpaper();
}

LRESULT CALLBACK MonitorManager::ControllerWindowProc(HWND hwnd, UINT uMsg, WPARAM wParam, LPARAM lParam)
{
    MonitorManager* self = nullptr;

    if (uMsg == WM_NCCREATE)
    {
        auto* createStruct = reinterpret_cast<CREATESTRUCTW*>(lParam);
        self = reinterpret_cast<MonitorManager*>(createStruct->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        self->m_controllerHwnd = hwnd;
    }
    else
    {
        self = reinterpret_cast<MonitorManager*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    }

    if (self)
    {
        return self->HandleControllerMessage(uMsg, wParam, lParam);
    }

    return DefWindowProcW(hwnd, uMsg, wParam, lParam);
}

LRESULT MonitorManager::HandleControllerMessage(UINT uMsg, WPARAM wParam, LPARAM lParam)
{
    // المرحلة 2-أ: عند إعادة تشغيل explorer.exe تصل رسالة TaskbarCreated
    // نعيد إضافة Tray Icon ونشغّل مؤقتاً قصيراً لإعادة إيجاد WorkerW الجديدة وإعادة بناء النوافذ.
    if (m_wmTaskbarCreated != 0 && uMsg == m_wmTaskbarCreated)
    {
        m_trayIconAdded = false;
        AddTrayIcon();
        SetTimer(m_controllerHwnd, TIMER_REBUILD_WORKERW, 500, nullptr);
        return 0;
    }

    switch (uMsg)
    {
    case WM_TIMER:
        if (wParam == TIMER_REBUILD_WORKERW)
        {
            KillTimer(m_controllerHwnd, TIMER_REBUILD_WORKERW);
            if (FindWorkerW())
            {
                RebuildWallpapers();
            }
            return 0;
        }
        break;

    case WM_DISPLAYCHANGE:
        // المرحلة 2-أ + 2-ج: إعادة اكتشاف الشاشات وبناء النوافذ عند تغيير الدقة أو ترتيب الشاشات
        RebuildWallpapers();
        return 0;

    case WM_WTSSESSION_CHANGE:
        // المرحلة 2-د: إيقاف/استئناف عند قفل الجلسة (Win+L) أو فتحها
        m_performanceManager.OnSessionChange(wParam);
        return 0;

    case WM_HOTKEY:
        if (wParam == HOTKEY_EXIT_ID)
        {
            m_running = false;
            PostQuitMessage(0);
            return 0;
        }
        break;

    case WM_APP_SHOW_SETTINGS:
        OpenSettings();
        return 0;

    case WM_TRAYICON:
        if (lParam == WM_RBUTTONUP || lParam == WM_CONTEXTMENU)
        {
            ShowTrayContextMenu();
            return 0;
        }
        if (lParam == WM_LBUTTONDBLCLK)
        {
            OpenSettings();
            return 0;
        }
        break;

    case WM_COMMAND:
    {
        UINT cmdId = LOWORD(wParam);
        switch (cmdId)
        {
        case ID_TRAY_OPEN_SETTINGS:
            OpenSettings();
            return 0;

        case ID_TRAY_TOGGLE_PAUSE:
            ToggleWallpaperPause();
            return 0;

        case ID_TRAY_ABOUT:
            MessageBoxW(m_controllerHwnd, L"LiveWallpaperMVP\nVersion 1.0\nWin32 video desktop wallpaper.", L"About LiveWallpaperMVP", MB_OK | MB_ICONINFORMATION);
            return 0;

        case ID_TRAY_MODE_CIRCLE:
        {
            AppSettings updated = m_settings;
            updated.useVideoMode = false;
            ApplySettings(updated);
            return 0;
        }

        case ID_TRAY_MODE_VIDEO:
        {
            AppSettings updated = m_settings;
            if (updated.videoPath.empty())
            {
                if (!PromptForVideoFile(updated.videoPath))
                {
                    return 0;
                }
            }
            updated.useVideoMode = true;
            ApplySettings(updated);
            return 0;
        }

        case ID_TRAY_CHOOSE_VIDEO:
        {
            std::wstring chosenPath;
            if (PromptForVideoFile(chosenPath))
            {
                AppSettings updated = m_settings;
                updated.videoPath = chosenPath;
                updated.useVideoMode = true;
                ApplySettings(updated);
            }
            return 0;
        }

        case ID_TRAY_DISPLAY_SPAN:
        case ID_TRAY_DISPLAY_CLONE:
        case ID_TRAY_DISPLAY_PERMON:
        {
            AppSettings updated = m_settings;
            updated.displayMode = cmdId == ID_TRAY_DISPLAY_SPAN ? DisplayMode::Span :
                cmdId == ID_TRAY_DISPLAY_PERMON ? DisplayMode::PerMonitor : DisplayMode::Clone;
            ApplySettings(updated);
            return 0;
        }

        case ID_TRAY_TOGGLE_MUTE:
        case ID_TRAY_TOGGLE_PAUSE_FULLSCREEN:
        case ID_TRAY_TOGGLE_PAUSE_BATTERY:
        {
            AppSettings updated = m_settings;
            if (cmdId == ID_TRAY_TOGGLE_MUTE)
            {
                updated.muted = !updated.muted;
            }
            else if (cmdId == ID_TRAY_TOGGLE_PAUSE_FULLSCREEN)
            {
                updated.pauseOnFullscreen = !updated.pauseOnFullscreen;
            }
            else
            {
                updated.pauseOnBattery = !updated.pauseOnBattery;
            }
            ApplySettings(updated);
            return 0;
        }

        case ID_TRAY_RELOAD_SETTINGS:
        {
            AppSettings loaded;
            if (!m_settingsManager.Load(loaded))
            {
                MessageBoxW(m_controllerHwnd, L"Could not load settings.json.", L"LiveWallpaperMVP", MB_OK | MB_ICONERROR);
                return 0;
            }
            ApplySettings(loaded, false);
            return 0;
        }

        case ID_TRAY_EXIT:
            m_running = false;
            PostQuitMessage(0);
            return 0;

        default:
            break;
        }
        break;
    }

    case WM_QUERYENDSESSION:
        return TRUE;

    case WM_ENDSESSION:
        if (wParam == TRUE)
        {
            Shutdown();
        }
        return 0;

    case WM_CLOSE:
        m_running = false;
        PostQuitMessage(0);
        return 0;

    case WM_DESTROY:
        m_running = false;
        m_controllerHwnd = nullptr;
        return 0;

    default:
        break;
    }

    return DefWindowProcW(m_controllerHwnd ? m_controllerHwnd : nullptr, uMsg, wParam, lParam);
}
