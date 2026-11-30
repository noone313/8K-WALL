#pragma once

#include <windows.h>
#include <chrono>

struct AppSettings;

// فئة إدارة الأداء وتوفير الطاقة:
// - كشف تطبيقات ملء الشاشة (الألعاب / الفيديو)
// - مراقبة قفل/فتح جلسة ويندوز (Win+L)
// - مراقبة حالة البطارية
// - خفض معدل الإطارات تكيّفياً (Adaptive FPS) عند الخمول
class PerformanceManager
{
public:
    PerformanceManager() = default;
    ~PerformanceManager();

    PerformanceManager(const PerformanceManager&) = delete;
    PerformanceManager& operator=(const PerformanceManager&) = delete;

    // تسجيل نافذة التحكم لاستقبال إشعارات قفل/فتح الجلسة (WM_WTSSESSION_CHANGE)
    bool Initialize(HWND controllerHwnd);
    void Shutdown();

    // استدعاء دوري من الحلقة الرئيسية لتحديث حالات ملء الشاشة والبطارية والخمول
    void Update(const AppSettings& settings);

    // معالجة رسالة WM_WTSSESSION_CHANGE
    void OnSessionChange(WPARAM wParam);

    // هل يجب إيقاف الرسم وتشغيل الفيديو مؤقتاً الآن؟
    bool ShouldPause(const AppSettings& settings) const;

    // معدل الإطارات المستهدف حالياً (60 FPS عند التفاعل، 10 FPS عند الخمول > 30 ثانية)
    double GetTargetFps() const { return m_targetFps; }

    bool IsFullscreen() const { return m_isFullscreen; }
    bool IsSessionLocked() const { return m_isSessionLocked; }
    bool IsOnBattery() const { return m_isOnBattery; }
    bool IsIdle() const { return m_isIdle; }

private:
    void CheckFullscreen();
    void CheckBatteryStatus();
    void CheckUserIdle();

private:
    static constexpr DWORD IDLE_THRESHOLD_MS = 30000;        // 30 ثانية
    static constexpr double ACTIVE_FPS = 60.0;
    static constexpr double IDLE_FPS = 10.0;

    HWND m_controllerHwnd = nullptr;
    bool m_wtsRegistered = false;

    bool m_isFullscreen = false;
    bool m_isSessionLocked = false;
    bool m_isOnBattery = false;
    bool m_isIdle = false;
    double m_targetFps = ACTIVE_FPS;

    std::chrono::steady_clock::time_point m_lastFullscreenCheck{};
    std::chrono::steady_clock::time_point m_lastBatteryCheck{};
};
