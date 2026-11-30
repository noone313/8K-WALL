#include "PerformanceManager.h"
#include "Settings.h"

#include <shellapi.h>
#include <wtsapi32.h>

PerformanceManager::~PerformanceManager()
{
    Shutdown();
}

bool PerformanceManager::Initialize(HWND controllerHwnd)
{
    m_controllerHwnd = controllerHwnd;

    // تسجيل النافذة لاستلام إشعارات قفل الجلسة وفتحها (WTS_SESSION_LOCK / WTS_SESSION_UNLOCK)
    if (m_controllerHwnd)
    {
        m_wtsRegistered = (WTSRegisterSessionNotification(m_controllerHwnd, NOTIFY_FOR_THIS_SESSION) != FALSE);
    }

    // إجراء فحص أولي فوري لحالة الطاقة وملء الشاشة
    CheckFullscreen();
    CheckBatteryStatus();
    CheckUserIdle();

    return true;
}

void PerformanceManager::Shutdown()
{
    if (m_wtsRegistered && m_controllerHwnd && IsWindow(m_controllerHwnd))
    {
        WTSUnRegisterSessionNotification(m_controllerHwnd);
    }
    m_wtsRegistered = false;
    m_controllerHwnd = nullptr;
}

void PerformanceManager::OnSessionChange(WPARAM wParam)
{
    // الجزء الحساس: إيقاف الخلفية فوراً عند قفل الشاشة (Win+L) لتقليل الاستهلاك إلى الصفر تقريباً
    if (wParam == WTS_SESSION_LOCK)
    {
        m_isSessionLocked = true;
    }
    else if (wParam == WTS_SESSION_UNLOCK)
    {
        m_isSessionLocked = false;
    }
}

void PerformanceManager::Update(const AppSettings& settings)
{
    auto now = std::chrono::steady_clock::now();

    // فحص حالة ملء الشاشة كل 350 مللي ثانية لتجنب استدعاءات Shell المتكررة
    if (settings.pauseOnFullscreen)
    {
        if (m_lastFullscreenCheck.time_since_epoch().count() == 0 ||
            std::chrono::duration_cast<std::chrono::milliseconds>(now - m_lastFullscreenCheck).count() >= 350)
        {
            CheckFullscreen();
            m_lastFullscreenCheck = now;
        }
    }
    else
    {
        m_isFullscreen = false;
    }

    // فحص حالة البطارية كل 1500 مللي ثانية
    if (settings.pauseOnBattery)
    {
        if (m_lastBatteryCheck.time_since_epoch().count() == 0 ||
            std::chrono::duration_cast<std::chrono::milliseconds>(now - m_lastBatteryCheck).count() >= 1500)
        {
            CheckBatteryStatus();
            m_lastBatteryCheck = now;
        }
    }
    else
    {
        m_isOnBattery = false;
    }

    // تحديث معدل الإطارات التكيفي (Adaptive FPS) بناءً على آخر تفاعل للمستخدم
    CheckUserIdle();
}

void PerformanceManager::CheckFullscreen()
{
    // الجزء الحساس: كشف Fullscreen عبر SHQueryUserNotificationState
    // تُرجع QUNS_RUNNING_D3D_FULL_SCREEN عند تشغيل لعبة بملء الشاشة الحصري،
    // وQUNS_BUSY عند تشغيل تطبيق أو مشغل فيديو بملء الشاشة أو وضع العرض التقديمي.
    QUERY_USER_NOTIFICATION_STATE state = QUNS_ACCEPTS_NOTIFICATIONS;
    if (SUCCEEDED(SHQueryUserNotificationState(&state)))
    {
        m_isFullscreen = (state == QUNS_BUSY || state == QUNS_RUNNING_D3D_FULL_SCREEN);
    }
}

void PerformanceManager::CheckBatteryStatus()
{
    SYSTEM_POWER_STATUS sps = {};
    if (GetSystemPowerStatus(&sps))
    {
        // ACLineStatus == 0 يعني أن الجهاز يعمل على البطارية (غير موصول بالشاحن)
        // على الأجهزة المكتبية بدون بطارية تكون القيمة 1 ولا يتفعل الإيقاف.
        m_isOnBattery = (sps.ACLineStatus == 0);
    }
}

void PerformanceManager::CheckUserIdle()
{
    LASTINPUTINFO lii = {};
    lii.cbSize = sizeof(LASTINPUTINFO);
    if (GetLastInputInfo(&lii))
    {
        // طرح unsigned يتعامل بأمان مع التفاف العداد كل 49.7 يوماً
        DWORD idleMs = GetTickCount() - lii.dwTime;
        m_isIdle = (idleMs >= IDLE_THRESHOLD_MS);
        m_targetFps = m_isIdle ? IDLE_FPS : ACTIVE_FPS;
    }
}

bool PerformanceManager::ShouldPause(const AppSettings& settings) const
{
    if (m_isSessionLocked)
    {
        return true;
    }
    if (settings.pauseOnFullscreen && m_isFullscreen)
    {
        return true;
    }
    if (settings.pauseOnBattery && m_isOnBattery)
    {
        return true;
    }
    return false;
}
