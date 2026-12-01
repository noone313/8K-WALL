#pragma once

#include "PerformanceManager.h"
#include "Settings.h"
#include "TrayMenu.h"

#include <windows.h>
#include <d2d1.h>
#include <wrl/client.h>

#include <memory>
#include <mutex>
#include <string>
#include <vector>

class SettingsWindow;
class VideoEngine;
class WallpaperWindow;

// بيانات شاشة عرض واحدة مستخلصة عبر EnumDisplayMonitors
struct MonitorInfo
{
    HMONITOR handle = nullptr;
    RECT bounds = {};
    bool isPrimary = false;
    std::wstring deviceName;
};

// المنسق المركزي للنظام (المرحلة 2-ج / 2-د / 2-هـ):
// - يدير نافذة تحكم عليا مخفية لاستقبال الرسائل العالمية (WM_DISPLAYCHANGE, TaskbarCreated, WM_WTSSESSION_CHANGE)
// - يدير شاشات العرض المتعددة (Span / Clone / PerMonitor)
// - يدير القائمة الجانبية (Tray Menu) والإعدادات (settings.json)
// - ينسق حالة الأداء والطاقة (Fullscreen / Lock / Battery / Adaptive FPS)
class MonitorManager
{
public:
    MonitorManager();
    ~MonitorManager();

    MonitorManager(const MonitorManager&) = delete;
    MonitorManager& operator=(const MonitorManager&) = delete;

    bool Initialize(HINSTANCE hInstance);
    void Shutdown();

    // تحديث الحالة (الفيديو، الأداء، الحركة) والرسم في كل دورة
    void Tick(float deltaTime);

    bool IsRunning() const { return m_running; }
    bool IsPaused() const { return m_userPaused; }
    double GetTargetFps() const { return m_performanceManager.GetTargetFps(); }
    HWND GetControllerHwnd() const { return m_controllerHwnd; }
    bool ApplySettings(const AppSettings& newSettings, bool persist = true, std::wstring* error = nullptr);
    void OpenSettings();
    bool ToggleWallpaperPause();
    bool AnyWallpaperNeedsRender() const;

    static constexpr UINT WM_APP_SHOW_SETTINGS = WM_APP + 20;
    static constexpr UINT WM_APP_APPLY_SETTINGS = WM_APP + 21;

    bool QueueApplySettings(const AppSettings& settings, std::wstring& error);

private:
    static constexpr UINT HOTKEY_EXIT_ID = 1;
    static constexpr UINT WM_TRAYICON = WM_APP + 1;
    static constexpr UINT TRAY_ICON_ID = 100;
    static constexpr UINT_PTR TIMER_REBUILD_WORKERW = 200;

    bool CreateControllerWindow(HINSTANCE hInstance);
    void DestroyControllerWindow();

    bool FindWorkerW();
    void EnumerateMonitors();
    bool RebuildWallpapers();
    void DestroyWallpapers();

    void AddTrayIcon();
    void RemoveTrayIcon();
    void UpdateTrayTooltip();
    void ShowTrayContextMenu();
    bool PromptForVideoFile(std::wstring& outPath) const;

    void ApplyPerformancePauseState(bool shouldPause);
    void RestoreDesktopWallpaper();

    static LRESULT CALLBACK ControllerWindowProc(HWND hwnd, UINT uMsg, WPARAM wParam, LPARAM lParam);
    LRESULT HandleControllerMessage(UINT uMsg, WPARAM wParam, LPARAM lParam);

private:
    HINSTANCE m_hInstance = nullptr;
    HWND m_controllerHwnd = nullptr;
    UINT m_wmTaskbarCreated = 0;

    HWND m_workerW = nullptr;
    HWND m_progman = nullptr;
    HWND m_defView = nullptr;              // SHELLDLL_DefView في تخطيط 24H2+
    bool m_raisedDesktop = false;          // Progman بلا WS_EX_NOREDIRECTIONBITMAP؟
    wchar_t m_originalWallpaper[MAX_PATH] = {};

    ULONG_PTR m_gdiplusToken = 0;
    bool m_gdiplusStarted = false;
    Microsoft::WRL::ComPtr<ID2D1Factory> m_d2dFactory;

    std::vector<MonitorInfo> m_monitors;
    RECT m_virtualBounds = {};

    std::vector<std::unique_ptr<WallpaperWindow>> m_windows;
    std::shared_ptr<VideoEngine> m_sharedVideoEngine;
    std::vector<std::shared_ptr<VideoEngine>> m_perMonitorEngines;
    std::unique_ptr<SettingsWindow> m_settingsWindow;

    AppSettings m_settings;
    SettingsManager m_settingsManager;
    PerformanceManager m_performanceManager;
    TrayMenu m_trayMenu;

    bool m_trayIconAdded = false;
    bool m_hotKeyRegistered = false;
    bool m_isPausedByPerformance = false;
    bool m_userPaused = false;
    bool m_running = false;
    bool m_cleanedUp = false;
    AppSettings m_pendingSettings;
    bool m_hasPendingSettings = false;
    mutable std::recursive_mutex m_renderMutex;
};
