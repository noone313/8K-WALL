#include "MonitorManager.h"
#include "Log.h"
#include "SettingsWindow.h"
#include "VideoEngine.h"
#include "WebWallpaperEngine.h"
#include "WallpaperWindow.h"
#include "resource.h"

#include <gdiplus.h>
#include <shellapi.h>
#include <shobjidl.h>
#include <wrl/client.h>

#include <algorithm>

// تعريف المنشئ هنا (حيث النوع الكامل مرئي) يمنع المترجم من توليد مسار تنظيف الاستثناءات داخل main.cpp
MonitorManager::MonitorManager() = default;

MonitorManager::~MonitorManager()
{
    Shutdown();
}

bool MonitorManager::ApplySettings(const AppSettings& newSettings, bool persist, std::wstring* error)
{
    std::lock_guard<std::recursive_mutex> lock(m_renderMutex);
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

    if (newSettings.useVideoMode)
    {
        if (newSettings.displayMode != DisplayMode::PerMonitor)
        {
            if (!newSettings.videoPath.empty() && GetFileAttributesW(newSettings.videoPath.c_str()) == INVALID_FILE_ATTRIBUTES)
            {
                return fail(L"The selected video file does not exist or cannot be accessed.");
            }
        }
        else
        {
            for (size_t i = 0; i < newSettings.perMonitorVideos.size(); ++i)
            {
                const std::wstring& path = newSettings.perMonitorVideos[i].empty()
                    ? newSettings.videoPath
                    : newSettings.perMonitorVideos[i];
                if (!path.empty() && GetFileAttributesW(path.c_str()) == INVALID_FILE_ATTRIBUTES)
                {
                    return fail(L"A selected video file for a display does not exist or cannot be accessed.");
                }
            }
            if (newSettings.perMonitorVideos.empty() && !newSettings.videoPath.empty() &&
                GetFileAttributesW(newSettings.videoPath.c_str()) == INVALID_FILE_ATTRIBUTES)
            {
                return fail(L"The selected video file does not exist or cannot be accessed.");
            }
        }
    }
    if (newSettings.useWebMode)
    {
        if (newSettings.useVideoMode)
        {
            return fail(L"Select either a video wallpaper or a Web wallpaper, not both.");
        }

        std::wstring resolvedPackagePath;
        if (!WebWallpaperEngine::ResolvePackageDirectory(newSettings.webPackagePath, resolvedPackagePath))
        {
            return fail(L"The selected Web package must be a local folder containing index.html.");
        }
    }

    const AppSettings previous = m_settings;
    const bool changedVideoPath = previous.videoPath != newSettings.videoPath;
    const bool changedPerMonitorPaths = previous.perMonitorVideos != newSettings.perMonitorVideos;
    const bool changedVideoMode = previous.useVideoMode != newSettings.useVideoMode;
    const bool changedWebPackagePath = newSettings.useWebMode &&
        previous.webPackagePath != newSettings.webPackagePath;
    const bool changedWebMode = previous.useWebMode != newSettings.useWebMode;
    const bool changedMuted = previous.muted != newSettings.muted;

    bool engineNeedsRebuild = false;
    if (newSettings.useVideoMode)
    {
        if (newSettings.displayMode == DisplayMode::PerMonitor)
        {
            engineNeedsRebuild = m_perMonitorEngines.size() != m_monitors.size();
            for (size_t i = 0; i < m_monitors.size(); ++i)
            {
                const std::wstring& overridePath = i < newSettings.perMonitorVideos.size()
                    ? newSettings.perMonitorVideos[i]
                    : std::wstring{};
                const std::wstring& path = overridePath.empty() ? newSettings.videoPath : overridePath;
                if (!path.empty() && (i >= m_perMonitorEngines.size() || !m_perMonitorEngines[i]))
                {
                    engineNeedsRebuild = true;
                }
            }
        }
        else if (!newSettings.videoPath.empty())
        {
            engineNeedsRebuild = !m_sharedVideoEngine;
        }
    }
    const bool rebuild = previous.displayMode != newSettings.displayMode || engineNeedsRebuild ||
        changedVideoMode || changedWebMode || changedWebPackagePath ||
        (newSettings.displayMode == DisplayMode::PerMonitor &&
            (changedVideoPath || changedPerMonitorPaths));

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
        if (changedVideoMode || changedVideoPath)
        {
            const bool useVideoForWindow = newSettings.useVideoMode && !newSettings.videoPath.empty();
            for (auto& window : m_windows)
            {
                if (window)
                {
                    window->SetVideoMode(useVideoForWindow);
                    window->SetNeedsRender(true);
                }
            }
        }

        if (m_sharedVideoEngine)
        {
            if (newSettings.useVideoMode && !newSettings.videoPath.empty() &&
                m_sharedVideoEngine->GetVideoPath() != newSettings.videoPath &&
                !m_sharedVideoEngine->SetSource(newSettings.videoPath))
            {
                m_settings = previous;
                for (auto& window : m_windows)
                {
                    if (window)
                    {
                        window->SetVideoMode(previous.useVideoMode && !previous.videoPath.empty());
                        window->SetNeedsRender(true);
                    }
                }
                return fail(L"Could not load the selected video file.");
            }
            if (changedMuted)
            {
                m_sharedVideoEngine->SetMuted(newSettings.muted);
            }
        }

        for (size_t i = 0; i < m_perMonitorEngines.size(); ++i)
        {
            auto& engine = m_perMonitorEngines[i];
            if (!engine)
            {
                continue;
            }
            if (newSettings.useVideoMode)
            {
                const std::wstring& overridePath = i < newSettings.perMonitorVideos.size()
                    ? newSettings.perMonitorVideos[i]
                    : std::wstring{};
                const std::wstring& path = overridePath.empty() ? newSettings.videoPath : overridePath;
                if (engine->GetVideoPath() != path && !engine->SetSource(path))
                {
                    m_settings = previous;
                    for (auto& window : m_windows)
                    {
                        if (window)
                        {
                            window->SetVideoMode(previous.useVideoMode && !previous.videoPath.empty());
                            window->SetNeedsRender(true);
                        }
                    }
                    return fail(L"Could not load the selected video file for a display.");
                }
            }
            if (changedMuted)
            {
                engine->SetMuted(newSettings.muted);
            }
        }
    }

    if (changedVideoPath || changedPerMonitorPaths || changedVideoMode ||
        changedWebMode || changedWebPackagePath)
    {
        for (auto& window : m_windows)
        {
            if (window)
            {
                window->SetNeedsRender(true);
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
            for (auto& window : m_windows)
            {
                if (window)
                {
                    window->SetVideoMode(previous.useVideoMode && !previous.videoPath.empty());
                    window->SetNeedsRender(true);
                }
            }
            if (m_sharedVideoEngine)
            {
                if (!previous.videoPath.empty() && m_sharedVideoEngine->GetVideoPath() != previous.videoPath)
                {
                    m_sharedVideoEngine->SetSource(previous.videoPath);
                }
                m_sharedVideoEngine->SetMuted(previous.muted);
            }
            for (size_t i = 0; i < m_perMonitorEngines.size(); ++i)
            {
                auto& engine = m_perMonitorEngines[i];
                if (engine)
                {
                    const std::wstring& overridePath = i < previous.perMonitorVideos.size()
                        ? previous.perMonitorVideos[i]
                        : std::wstring{};
                    const std::wstring& path = overridePath.empty() ? previous.videoPath : overridePath;
                    if (!path.empty() && engine->GetVideoPath() != path)
                    {
                        engine->SetSource(path);
                    }
                    engine->SetMuted(previous.muted);
                }
            }
        }
        const bool settingsRestored = m_settingsManager.Save(previous);
        return fail(settingsRestored
            ? L"Could not write the new settings.json. Previous runtime and file settings were restored."
            : L"Could not write the new settings.json or restore the previous settings file.");
    }

    UpdateTrayTooltip();
    return true;
}

bool MonitorManager::QueueApplySettings(const AppSettings& settings, std::wstring& error)
{
    std::lock_guard<std::recursive_mutex> lock(m_renderMutex);
    error.clear();
    if (!m_controllerHwnd)
    {
        error = L"Settings could not be queued because the application is shutting down.";
        return false;
    }

    m_pendingSettings = settings;
    m_hasPendingSettings = true;
    if (!PostMessageW(m_controllerHwnd, WM_APP_APPLY_SETTINGS, 0, 0))
    {
        m_hasPendingSettings = false;
        error = L"Settings could not be queued. Please try again.";
        return false;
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
            if (persist)
            {
                return QueueApplySettings(settings, error);
            }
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
    UpdateTrayTooltip();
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
    const bool settingsLoaded = m_settingsManager.Load(m_settings);
    LwLog(
        L"MonitorManager::Initialize: settings loaded=%d useVideoMode=%d displayMode=%d videoPath=%s",
        settingsLoaded ? 1 : 0,
        m_settings.useVideoMode ? 1 : 0,
        static_cast<int>(m_settings.displayMode),
        m_settings.videoPath.c_str()
    );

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

    const LONG_PTR progmanExStyle = GetWindowLongPtrW(m_progman, GWL_EXSTYLE);
    m_raisedDesktop = (progmanExStyle & WS_EX_NOREDIRECTIONBITMAP) != 0;

    DWORD_PTR result = 0;
    SetLastError(0);
    if (!SendMessageTimeoutW(m_progman, 0x052C, 0x0000000D, 0x00000001, SMTO_NORMAL, 1000, &result))
    {
        LwLog(L"FindWorkerW: first 0x052C failed error=%lu", GetLastError());
    }
    Sleep(200);

    result = 0;
    SetLastError(0);
    if (!SendMessageTimeoutW(m_progman, 0x052C, 0x0000000D, 0x00000001, SMTO_NORMAL, 1000, &result))
    {
        LwLog(L"FindWorkerW: second 0x052C failed error=%lu", GetLastError());
    }
    Sleep(200);

    struct WorkerWSearch
    {
        HWND defView = nullptr;
        HWND workerW = nullptr;
    };

    WorkerWSearch search;
    EnumWindows([](HWND topHandle, LPARAM lParam) -> BOOL
    {
        HWND shellView = FindWindowExW(topHandle, nullptr, L"SHELLDLL_DefView", nullptr);
        if (shellView != nullptr)
        {
            auto* result = reinterpret_cast<WorkerWSearch*>(lParam);
            result->defView = shellView;
            result->workerW = FindWindowExW(nullptr, topHandle, L"WorkerW", nullptr);
            return FALSE;
        }
        return TRUE;
    }, reinterpret_cast<LPARAM>(&search));

    m_defView = search.defView;
    HWND workerW = search.workerW;
    if (!workerW)
    {
        workerW = FindWindowExW(m_progman, nullptr, L"WorkerW", nullptr);
    }

    if (!workerW)
    {
        m_workerW = m_progman;
        LwLog(L"FindWorkerW: WorkerW unavailable; using Progman fallback host=%p", m_workerW);
    }
    else
    {
        m_workerW = workerW;
    }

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
    std::lock_guard<std::recursive_mutex> lock(m_renderMutex);
    DestroyWallpapers();

    if (!m_workerW || !IsWindow(m_workerW))
    {
        if (!FindWorkerW())
        {
            return false;
        }
    }

    EnumerateMonitors();

    bool wantVideo = false;
    if (m_settings.useVideoMode)
    {
        if (m_settings.displayMode == DisplayMode::PerMonitor)
        {
            for (size_t i = 0; i < m_monitors.size(); ++i)
            {
                const std::wstring& overridePath = i < m_settings.perMonitorVideos.size()
                    ? m_settings.perMonitorVideos[i]
                    : std::wstring{};
                const std::wstring& path = overridePath.empty() ? m_settings.videoPath : overridePath;
                wantVideo = wantVideo || !path.empty();
            }
            m_perMonitorEngines.resize(m_monitors.size());
        }
        else
        {
            wantVideo = !m_settings.videoPath.empty();
        }
    }

    // تجهيز محركات الفيديو وفق وضع الشاشات المختار
    if (wantVideo && (m_settings.displayMode == DisplayMode::Span || m_settings.displayMode == DisplayMode::Clone))
    {
        uint32_t outputWidth = 0;
        uint32_t outputHeight = 0;
        if (m_settings.displayMode == DisplayMode::Span)
        {
            outputWidth = static_cast<uint32_t>(m_virtualBounds.right - m_virtualBounds.left);
            outputHeight = static_cast<uint32_t>(m_virtualBounds.bottom - m_virtualBounds.top);
        }
        else
        {
            uint64_t largestMonitorArea = 0;
            for (const auto& monitor : m_monitors)
            {
                const uint32_t width = static_cast<uint32_t>(monitor.bounds.right - monitor.bounds.left);
                const uint32_t height = static_cast<uint32_t>(monitor.bounds.bottom - monitor.bounds.top);
                const uint64_t area = static_cast<uint64_t>(width) * height;
                if (area > largestMonitorArea)
                {
                    largestMonitorArea = area;
                    outputWidth = width;
                    outputHeight = height;
                }
            }
        }

        auto sharedEng = std::make_shared<VideoEngine>();
        const WallpaperDefinition source{ WallpaperType::Video, m_settings.videoPath };
        if (sharedEng->Initialize(source, m_settings.muted, outputWidth, outputHeight))
        {
            sharedEng->SetPaused(m_isPausedByPerformance);
            m_sharedVideoEngine = std::move(sharedEng);
        }
        else
        {
            LwLog(L"RebuildWallpapers: shared video initialization failed for path=%s", m_settings.videoPath.c_str());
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
                const std::wstring& overridePath = i < m_settings.perMonitorVideos.size()
                    ? m_settings.perMonitorVideos[i]
                    : std::wstring{};
                const std::wstring& path = overridePath.empty() ? m_settings.videoPath : overridePath;
                if (!path.empty())
                {
                    const uint32_t outputWidth = static_cast<uint32_t>(m_monitors[i].bounds.right - m_monitors[i].bounds.left);
                    const uint32_t outputHeight = static_cast<uint32_t>(m_monitors[i].bounds.bottom - m_monitors[i].bounds.top);
                    auto perEng = std::make_shared<VideoEngine>();
                    const WallpaperDefinition source{ WallpaperType::Video, path };
                    if (perEng->Initialize(source, m_settings.muted, outputWidth, outputHeight))
                    {
                        perEng->SetPaused(m_isPausedByPerformance);
                        m_perMonitorEngines[i] = perEng;
                        windowEngine = perEng;
                    }
                    else
                    {
                        LwLog(L"RebuildWallpapers: video initialization failed for display %zu path=%s", i, path.c_str());
                    }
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
            nullptr,
            m_workerW == m_progman,
            m_d2dFactory.Get(),
            m_monitors[i].bounds,
            m_virtualBounds,
            m_settings.displayMode,
            useVideoForWindow,
            windowEngine))
        {
            if (m_settings.useWebMode)
            {
                const WallpaperDefinition source{ WallpaperType::Web, m_settings.webPackagePath };
                if (!window->SetWebWallpaper(source))
                {
                    LwLog(L"RebuildWallpapers: could not initialize Web wallpaper for display %zu", i);
                    window->Shutdown();
                    DestroyWallpapers();
                    return false;
                }
            }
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
    LwLog(L"MonitorManager::Initialize/Rebuild: displays=%zu", m_monitors.size());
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
    UpdateTrayTooltip();
}

bool MonitorManager::AnyWallpaperNeedsRender() const
{
    for (const auto& window : m_windows)
    {
        if (window && window->NeedsRender())
        {
            return true;
        }
    }
    return false;
}

void MonitorManager::Tick(float deltaTime)
{
    std::lock_guard<std::recursive_mutex> lock(m_renderMutex);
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

    if (!m_sharedVideoEngine && m_perMonitorEngines.empty() && !AnyWallpaperNeedsRender())
    {
        return;
    }

    // لا تُحدّث إطارات الفيديو ولا تستدعِ Media Foundation في نمط الكرة.
    if (m_settings.useVideoMode)
    {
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
    nid.hIcon = LoadIconW(m_hInstance, MAKEINTRESOURCEW(IDI_APP_ICON));
    if (!nid.hIcon)
    {
        nid.hIcon = LoadIconW(nullptr, IDI_APPLICATION);
    }
    wcscpy_s(nid.szTip, L"LiveWallpaperMVP - Playing");

    if (Shell_NotifyIconW(NIM_ADD, &nid))
    {
        m_trayIconAdded = true;
        UpdateTrayTooltip();
    }
    else
    {
        LwLog(L"AddTrayIcon: Shell_NotifyIconW failed error=%lu", GetLastError());
    }
}

void MonitorManager::UpdateTrayTooltip()
{
    if (!m_controllerHwnd || !m_trayIconAdded)
    {
        return;
    }

    NOTIFYICONDATAW nid = {};
    nid.cbSize = sizeof(NOTIFYICONDATAW);
    nid.hWnd = m_controllerHwnd;
    nid.uID = TRAY_ICON_ID;
    nid.uFlags = NIF_TIP;
    const wchar_t* status = (m_userPaused || m_isPausedByPerformance) ? L"Paused" : L"Playing";
    wcscpy_s(nid.szTip, (std::wstring(L"LiveWallpaperMVP - ") + status).c_str());
    if (!Shell_NotifyIconW(NIM_MODIFY, &nid))
    {
        LwLog(L"UpdateTrayTooltip: Shell_NotifyIconW failed error=%lu", GetLastError());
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

    const TrayMenuState state = { m_userPaused, m_settings.muted };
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
    outPath.clear();
    const auto reportFailure = [this](const wchar_t* operation, HRESULT hr)
    {
        LwLog(L"PromptForVideoFile: %s failed hr=0x%08lX", operation, static_cast<unsigned long>(hr));
        MessageBoxW(
            m_controllerHwnd,
            L"Could not open the video picker. Try again or choose a video from Settings.",
            L"Video picker",
            MB_OK | MB_ICONERROR
        );
    };

    Microsoft::WRL::ComPtr<IFileOpenDialog> dialog;
    HRESULT hr = CoCreateInstance(
        CLSID_FileOpenDialog,
        nullptr,
        CLSCTX_INPROC_SERVER,
        IID_PPV_ARGS(dialog.GetAddressOf())
    );
    if (FAILED(hr))
    {
        reportFailure(L"CoCreateInstance", hr);
        return false;
    }

    FILEOPENDIALOGOPTIONS options = {};
    hr = dialog->GetOptions(&options);
    if (FAILED(hr))
    {
        reportFailure(L"GetOptions", hr);
        return false;
    }
    options |= FOS_FORCEFILESYSTEM | FOS_PATHMUSTEXIST | FOS_FILEMUSTEXIST | FOS_NOCHANGEDIR;
    hr = dialog->SetOptions(options);
    if (FAILED(hr))
    {
        reportFailure(L"SetOptions", hr);
        return false;
    }

    static const COMDLG_FILTERSPEC filters[] = {
        { L"Video files", L"*.mp4;*.wmv;*.avi;*.mkv" },
        { L"All files", L"*.*" }
    };
    hr = dialog->SetTitle(L"Select a video wallpaper");
    if (SUCCEEDED(hr))
    {
        hr = dialog->SetFileTypes(static_cast<UINT>(_countof(filters)), filters);
    }
    if (FAILED(hr))
    {
        reportFailure(L"Configure file types", hr);
        return false;
    }

    hr = dialog->Show(m_controllerHwnd);
    if (hr == HRESULT_FROM_WIN32(ERROR_CANCELLED))
    {
        return false;
    }
    if (FAILED(hr))
    {
        reportFailure(L"Show", hr);
        return false;
    }

    Microsoft::WRL::ComPtr<IShellItem> item;
    hr = dialog->GetResult(&item);
    if (FAILED(hr))
    {
        reportFailure(L"GetResult", hr);
        return false;
    }

    PWSTR selectedPath = nullptr;
    hr = item->GetDisplayName(SIGDN_FILESYSPATH, &selectedPath);
    if (FAILED(hr) || !selectedPath)
    {
        if (selectedPath)
        {
            CoTaskMemFree(selectedPath);
        }
        reportFailure(L"GetDisplayName", FAILED(hr) ? hr : E_POINTER);
        return false;
    }
    outPath = selectedPath;
    CoTaskMemFree(selectedPath);
    return true;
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
    std::lock_guard<std::recursive_mutex> lock(m_renderMutex);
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

    case WM_APP_APPLY_SETTINGS:
        if (m_hasPendingSettings)
        {
            std::wstring error;
            const AppSettings settings = m_pendingSettings;
            m_hasPendingSettings = false;
            const bool succeeded = ApplySettings(settings, true, &error);
            if (m_settingsWindow)
            {
                m_settingsWindow->CompleteApply(succeeded, error);
            }
            else if (!succeeded)
            {
                LwLog(L"Queued ApplySettings failed after settings window closed: %s", error.c_str());
                MessageBoxW(m_controllerHwnd, error.c_str(), L"LiveWallpaperMVP Settings", MB_OK | MB_ICONERROR);
            }
        }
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
            updated.useWebMode = false;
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
            updated.useWebMode = false;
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
                updated.useWebMode = false;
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
