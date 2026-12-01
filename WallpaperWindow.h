#pragma once

#include "CompositionRenderer.h"
#include "Settings.h"
#include "WallpaperSource.h"

#include <windows.h>
#include <objidl.h>
#include <gdiplus.h>
#include <d2d1.h>
#include <wrl/client.h>

#include <cstdint>
#include <memory>

class VideoEngine;
class WebWallpaperEngine;

// فئة إدارة نافذة خلفية واحدة على شاشة محددة (قابلة للتعدد مع MonitorManager)
// تدعم نمطين للرسم:
// 1. نمط الدائرة المتحركة (افتراضي)
// 2. نمط الفيديو (MP4 / WMV) مع دعم القص لوضع Span
//
// العرض يتم عبر DirectComposition (D3D11 + Direct2D) لأنه المسار الوحيد المرئي
// على ويندوز 11 24H2+، مع الإبقاء على مسار GDI+ كخطة بديلة للأنظمة القديمة.
class WallpaperWindow
{
public:
    WallpaperWindow();
    ~WallpaperWindow();

    WallpaperWindow(const WallpaperWindow&) = delete;
    WallpaperWindow& operator=(const WallpaperWindow&) = delete;

    // تهيئة نافذة الشاشة وربطها بطبقة سطح المكتب
    // desktopHost: النافذة الأم (WorkerW في التخطيط القديم، Progman في تخطيط 24H2+)
    // desktopInsertAfter: النافذة التي تُدرج بعدها في Z-Order (SHELLDLL_DefView) أو nullptr
    bool Initialize(
        HINSTANCE hInstance,
        HWND desktopHost,
        HWND desktopInsertAfter,
        bool parentIsProgman,
        ID2D1Factory* d2dFactory,
        const RECT& monitorBounds,
        const RECT& virtualBounds,
        DisplayMode displayMode,
        bool useVideoMode,
        std::shared_ptr<VideoEngine> videoEngine
    );

    bool SetWebWallpaper(const WallpaperDefinition& wallpaper);

    // تحديث الأبعاد والحدود عند تغيير الشاشات (WM_DISPLAYCHANGE)
    void SetVideoMode(bool useVideoMode) { m_useVideoMode = useVideoMode; m_needsRender = true; }

    bool UpdateLayout(
        const RECT& monitorBounds,
        const RECT& virtualBounds,
        DisplayMode displayMode
    );

    // تحديث حركة الدائرة (في النمط الافتراضي أو الاحتياطي)
    void Update(float deltaTime);

    // رسم الإطار الحالي (فيديو عبر Direct2D أو دائرة عبر GDI+)
    void Render();

    // إغلاق نظيف وفك الارتباط عن WorkerW
    void Shutdown();

    HWND GetHwnd() const { return m_hwnd; }
    const RECT& GetMonitorBounds() const { return m_monitorBounds; }
    bool NeedsRender() const { return m_needsRender; }
    void SetNeedsRender(bool needsRender) { m_needsRender = needsRender; }

private:
    bool CreateWallpaperWindow(HINSTANCE hInstance);
    bool CreateBackBuffer();
    void DestroyBackBuffer();

    bool EnsureD2DResources();
    void ReleaseD2DResources();

    void RenderCircleGdiPlus();
    bool RenderVideoDirect2D(bool uploadNewFrame);

    // مسار DirectComposition (المرئي على ويندوز 11 24H2+)
    void RenderCircleComposition();
    void RenderVideoComposition(bool uploadNewFrame);
    bool EnsureStatusTextFormat();

    // حساب مستطيل القص من الفيديو بناءً على وضع الشاشات (Span / Clone / PerMonitor)
    D2D1_RECT_F ComputeVideoSourceRect(uint32_t videoWidth, uint32_t videoHeight) const;

    static LRESULT CALLBACK WindowProc(HWND hwnd, UINT uMsg, WPARAM wParam, LPARAM lParam);
    LRESULT HandleMessage(UINT uMsg, WPARAM wParam, LPARAM lParam);

private:
    HINSTANCE m_hInstance = nullptr;
    HWND m_hwnd = nullptr;
    HWND m_workerW = nullptr;
    HWND m_desktopInsertAfter = nullptr;
    bool m_parentIsProgman = false;

    RECT m_monitorBounds = {};
    RECT m_virtualBounds = {};
    int m_width = 0;
    int m_height = 0;

    DisplayMode m_displayMode = DisplayMode::Clone;
    bool m_useVideoMode = false;
    bool m_needsRender = true;
    bool m_cleanedUp = false;

    // موارد الرسم المزدوج لـ GDI+ (نمط الدائرة المتحركة)
    HDC m_memDC = nullptr;
    HBITMAP m_backBuffer = nullptr;
    HBITMAP m_oldBitmap = nullptr;

    // موارد العرض المشترك (DirectComposition + D3D11 + Direct2D)
    CompositionRenderer m_composition;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> m_statusTextFormat;

    // موارد Direct2D القديمة (خطة بديلة للأنظمة قبل ويندوز 11 24H2)
    ID2D1Factory* m_d2dFactory = nullptr; // مملوك لـ MonitorManager
    Microsoft::WRL::ComPtr<ID2D1HwndRenderTarget> m_d2dTarget;
    Microsoft::WRL::ComPtr<IWICImagingFactory> m_wicFactory;
    Microsoft::WRL::ComPtr<ID2D1Bitmap> m_videoBitmap;
    uint32_t m_videoTexWidth = 0;
    uint32_t m_videoTexHeight = 0;
    uint64_t m_lastFrameId = 0;

    std::shared_ptr<VideoEngine> m_videoEngine;
    std::unique_ptr<WebWallpaperEngine> m_webEngine;

    // متغيرات حركة الدائرة التجريبية (النمط الافتراضي / الاحتياطي)
    float m_circleX = 120.0f;
    float m_circleY = 0.0f;
    float m_circleRadius = 50.0f;
    float m_speedX = 340.0f;
    float m_elapsedTime = 0.0f;
};
