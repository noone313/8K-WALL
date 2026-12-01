#include "Log.h"
#include "MonitorManager.h"

#include <timeapi.h>

#include <algorithm>
#include <chrono>

namespace
{
    // فشل صامت غير مقبول: أي استثناء غير معالج يُسجَّل ويُعرض للمستخدم برسالة واضحة
    LONG WINAPI HandleUnhandledException(_In_ EXCEPTION_POINTERS* exceptionInfo)
    {
        const DWORD exceptionCode =
            (exceptionInfo != nullptr && exceptionInfo->ExceptionRecord != nullptr)
                ? exceptionInfo->ExceptionRecord->ExceptionCode
                : 0;
        const void* exceptionAddress =
            (exceptionInfo != nullptr && exceptionInfo->ExceptionRecord != nullptr)
                ? exceptionInfo->ExceptionRecord->ExceptionAddress
                : nullptr;

        LwLog(
            L"Unhandled exception: code=0x%08lX address=%p",
            static_cast<unsigned long>(exceptionCode),
            exceptionAddress
        );

        wchar_t message[512] = {};
        _snwprintf_s(
            message,
            _countof(message),
            _TRUNCATE,
            L"An unexpected error occurred in LiveWallpaperMVP.\n\nError code: 0x%08lX\nSee LiveWallpaperMVP.log next to the application for details.",
            static_cast<unsigned long>(exceptionCode)
        );

        MessageBoxW(nullptr, message, L"LiveWallpaperMVP - Error", MB_OK | MB_ICONERROR);
        return EXCEPTION_EXECUTE_HANDLER;
    }
}

// نقطة الدخول لتطبيق Win32 GUI (بدون نافذة Console سوداء)
int WINAPI wWinMain(
    _In_ HINSTANCE hInstance,
    _In_opt_ HINSTANCE hPrevInstance,
    _In_ LPWSTR lpCmdLine,
    _In_ int nCmdShow)
{
    UNREFERENCED_PARAMETER(hPrevInstance);
    UNREFERENCED_PARAMETER(lpCmdLine);
    UNREFERENCED_PARAMETER(nCmdShow);

    HANDLE hMutex = CreateMutexW(nullptr, TRUE, L"LiveWallpaperMVP_SingleInstance");
    if (!hMutex)
    {
        MessageBoxW(nullptr, L"Could not create the single-instance lock.", L"LiveWallpaperMVP", MB_OK | MB_ICONERROR);
        return -1;
    }
    if (GetLastError() == ERROR_ALREADY_EXISTS)
    {
        HWND existing = FindWindowW(L"LiveWallpaperControllerClass", nullptr);
        if (existing)
        {
            PostMessageW(existing, MonitorManager::WM_APP_SHOW_SETTINGS, 0, 0);
            SetForegroundWindow(existing);
        }
        CloseHandle(hMutex);
        return 0;
    }

    LwLogReset();
    LwLog(L"==== LiveWallpaperMVP started ====");
    SetUnhandledExceptionFilter(HandleUnhandledException);

    // تفعيل الوعي بدقة الشاشة (DPI Awareness) للحصول على الأبعاد الفيزيائية الحقيقية للشاشة
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);

    // تهيئة COM مطلوبة لـ Media Foundation و WIC و Direct2D
    HRESULT hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    if (FAILED(hr))
    {
        LwLog(L"CoInitializeEx failed hr=0x%08lX", static_cast<unsigned long>(hr));
        MessageBoxW(nullptr, L"COM initialization failed.", L"Initialization Error", MB_OK | MB_ICONERROR);
        ReleaseMutex(hMutex);
        CloseHandle(hMutex);
        return -1;
    }

    // رفع دقة مؤقت Sleep في ويندوز إلى 1 مللي ثانية
    timeBeginPeriod(1);

    // المرحلة 2-أ: إنشاء WaitableTimer عالي الدقة بدلاً من حلقة Sleep + YieldProcessor
    // CREATE_WAITABLE_TIMER_HIGH_RESOLUTION متاح منذ Windows 10 1803+، ويعطي دقة أقل من 1 مللي ثانية
    // مع استهلاك CPU أقل بكثير من حلقة الانتظار المشغول (Busy-Wait).
    HANDLE hTimer = CreateWaitableTimerExW(
        nullptr,
        nullptr,
        CREATE_WAITABLE_TIMER_HIGH_RESOLUTION,
        TIMER_ALL_ACCESS
    );

    // خطة بديلة لأنظمة أقدم من Windows 10 1803 لا تدعم HIGH_RESOLUTION
    if (!hTimer)
    {
        hTimer = CreateWaitableTimerW(nullptr, TRUE, nullptr);
    }

    MonitorManager manager;
    if (!manager.Initialize(hInstance))
    {
        LwLog(L"MonitorManager::Initialize failed; exiting after reporting the cause to the user");
        MessageBoxW(
            nullptr,
            L"Application initialization failed (MonitorManager::Initialize).\n\nSee LiveWallpaperMVP.log next to the application for details.",
            L"Initialization Error",
            MB_OK | MB_ICONERROR
        );
        if (hTimer)
        {
            CloseHandle(hTimer);
        }
        timeEndPeriod(1);
        CoUninitialize();
        ReleaseMutex(hMutex);
        CloseHandle(hMutex);
        return -1;
    }

    using Clock = std::chrono::steady_clock;
    auto previousTime = Clock::now();
    MSG msg = {};
    bool quitRequested = false;
    uint64_t frameCount = 0;

    // حلقة الرسائل والرسم الرئيسية
    while (!quitRequested && manager.IsRunning())
    {
        // معالجة جميع رسائل ويندوز المنتظرة دون حجب التنفيذ
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE))
        {
            if (msg.message == WM_QUIT)
            {
                quitRequested = true;
                break;
            }
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }

        if (quitRequested || !manager.IsRunning())
        {
            break;
        }

        // حساب معدل الإطارات المستهدف (يتغير تكيّفياً: 60 FPS نشط، 10 FPS خمول)
        double targetFps = manager.GetTargetFps();
        if (!(targetFps > 1.0))
        {
            // حماية من القسمة على صفر إن فشل قياس حالة الخمول
            targetFps = 60.0;
        }

        auto frameDuration = std::chrono::duration_cast<Clock::duration>(
            std::chrono::duration<double>(1.0 / targetFps)
        );

        auto frameStart = Clock::now();
        float deltaTime = std::chrono::duration<float>(frameStart - previousTime).count();
        previousTime = frameStart;

        // تقييد deltaTime لمنع القفزات المفاجئة في الحركة
        deltaTime = (std::min)(deltaTime, 0.1f);

        // تحديث منطق الحركة ورسم الإطار الجديد (يتخطى الرسم تلقائياً عند الإيقاف المؤقت)
        if (frameCount < 10 || (frameCount % 300) == 0)
        {
            LwLog(
                L"Tick: frame=%llu needsRender=%d IsRunning=%d targetFps=%.2f",
                static_cast<unsigned long long>(frameCount),
                manager.AnyWallpaperNeedsRender() ? 1 : 0,
                manager.IsRunning() ? 1 : 0,
                targetFps
            );
        }
        manager.Tick(deltaTime);
        ++frameCount;

        // مزامنة التوقيت عبر WaitableTimer عالي الدقة
        if (hTimer)
        {
            auto frameTargetEnd = frameStart + frameDuration;
            auto now = Clock::now();
            if (now < frameTargetEnd)
            {
                auto remainingUs = std::chrono::duration_cast<std::chrono::microseconds>(frameTargetEnd - now).count();
                if (remainingUs > 500)
                {
                    // القيمة السالبة تعني انتظاراً نسبياً (بوحدات 100 نانو ثانية)
                    LARGE_INTEGER dueTime;
                    dueTime.QuadPart = -(static_cast<LONGLONG>(remainingUs) * 10);
                    if (SetWaitableTimer(hTimer, &dueTime, 0, nullptr, nullptr, FALSE))
                    {
                        // MsgWaitForMultipleObjects يسمح بمعالجة الرسائل أثناء الانتظار
                        // بدلاً من WaitForSingleObject الذي يحجب الرسائل تماماً
                        MsgWaitForMultipleObjects(1, &hTimer, FALSE, static_cast<DWORD>(remainingUs / 1000 + 2), QS_ALLINPUT);
                    }
                }
            }
        }
        else
        {
            // بديل بسيط إذا فشل إنشاء WaitableTimer (نادر جداً)
            Sleep(1);
        }
    }

    LwLog(
        L"Message loop ended (quitRequested=%d IsRunning=%d frames=%llu)",
        quitRequested ? 1 : 0,
        manager.IsRunning() ? 1 : 0,
        static_cast<unsigned long long>(frameCount)
    );

    // الإنهاء النظيف واستعادة سطح المكتب الأصلي
    manager.Shutdown();

    if (hTimer)
    {
        CloseHandle(hTimer);
    }

    timeEndPeriod(1);
    CoUninitialize();

    LwLog(L"==== LiveWallpaperMVP exited ====");
    LwLogClose();
    ReleaseMutex(hMutex);
    CloseHandle(hMutex);
    return static_cast<int>(msg.wParam);
}
