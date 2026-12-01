#include "WallpaperWindow.h"
#include "Log.h"
#include "VideoEngine.h"

#include <d2d1_1helper.h>

#include <algorithm>
#include <cmath>

WallpaperWindow::~WallpaperWindow()
{
    Shutdown();
}

bool WallpaperWindow::Initialize(
    HINSTANCE hInstance,
    HWND desktopHost,
    HWND desktopInsertAfter,
    bool parentIsProgman,
    ID2D1Factory* d2dFactory,
    const RECT& monitorBounds,
    const RECT& virtualBounds,
    DisplayMode displayMode,
    bool useVideoMode,
    std::shared_ptr<VideoEngine> videoEngine)
{
    Shutdown();
    m_cleanedUp = false;

    m_hInstance = hInstance;
    m_workerW = desktopHost;
    m_desktopInsertAfter = desktopInsertAfter;
    m_parentIsProgman = parentIsProgman;
    m_d2dFactory = d2dFactory;
    m_monitorBounds = monitorBounds;
    m_virtualBounds = virtualBounds;
    m_displayMode = displayMode;
    m_useVideoMode = useVideoMode;
    m_videoEngine = std::move(videoEngine);

    m_width = m_monitorBounds.right - m_monitorBounds.left;
    m_height = m_monitorBounds.bottom - m_monitorBounds.top;

    LwLog(
        L"WallpaperWindow::Initialize: host=%p insertAfter=%p raised=%d bounds=(%ld,%ld)-(%ld,%ld) size=%dx%d useVideo=%d",
        m_workerW,
        m_desktopInsertAfter,
        m_parentIsProgman ? 1 : 0,
        m_monitorBounds.left, m_monitorBounds.top, m_monitorBounds.right, m_monitorBounds.bottom,
        m_width, m_height,
        m_useVideoMode ? 1 : 0
    );

    if (!m_workerW || m_width <= 0 || m_height <= 0)
    {
        LwLog(L"WallpaperWindow: invalid parameters host=%p %dx%d", m_workerW, m_width, m_height);
        return false;
    }

    if (!CreateWallpaperWindow(hInstance))
    {
        LwLog(L"WallpaperWindow::Initialize: CreateWallpaperWindow failed error=%lu", GetLastError());
        return false;
    }
    LwLog(L"WallpaperWindow::Initialize: m_hwnd=%p", m_hwnd);

    // الطبقة المرئية الأساسية: DirectComposition + D3D11/D2D.
    // هي المسار الوحيد الذي يُركّب محتواه على سطح المكتب في ويندوز 11 24H2+.
    if (!m_composition.Initialize(m_hwnd, m_width, m_height))
    {
        LwLog(L"WallpaperWindow: DirectComposition initialization failed; falling back to GDI+");

        // المخزن المؤقت لـ GDI+ مطلوب فقط في المسار الاحتياطي
        if (!CreateBackBuffer())
        {
            Shutdown();
            return false;
        }
    }

    m_circleY = static_cast<float>(m_height) * 0.5f;
    m_circleX = m_circleRadius + 40.0f;

    LwLog(
        L"WallpaperWindow: first render useVideoMode=%d hasVideoEngine=%d frameId=%llu needsRender=%d compositionReady=%d hwnd=%p",
        m_useVideoMode ? 1 : 0,
        m_videoEngine ? 1 : 0,
        static_cast<unsigned long long>(m_videoEngine ? m_videoEngine->GetFrameId() : 0),
        m_needsRender ? 1 : 0,
        m_composition.IsReady() ? 1 : 0,
        m_hwnd
    );
    Render();
    return true;
}

bool WallpaperWindow::CreateWallpaperWindow(HINSTANCE hInstance)
{
    WNDCLASSEXW wc = {};
    wc.cbSize = sizeof(WNDCLASSEXW);
    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = WallpaperWindow::WindowProc;
    wc.hInstance = hInstance;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hbrBackground = nullptr;
    wc.lpszClassName = L"LiveWallpaperChildWindowClass";

    if (!RegisterClassExW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS)
    {
        return false;
    }

    DWORD exStyle = WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE;

    m_hwnd = CreateWindowExW(
        exStyle,
        wc.lpszClassName,
        L"LiveWallpaperScreen",
        WS_POPUP,
        m_monitorBounds.left,
        m_monitorBounds.top,
        m_width,
        m_height,
        nullptr,
        nullptr,
        hInstance,
        this
    );

    if (!m_hwnd)
    {
        return false;
    }

    if (!SetLayeredWindowAttributes(m_hwnd, 0, 255, LWA_ALPHA))
    {
        LwLog(L"WallpaperWindow: SetLayeredWindowAttributes failed error=%lu", GetLastError());
        DestroyWindow(m_hwnd);
        m_hwnd = nullptr;
        return false;
    }
    LwLog(L"LayeredWindowAttributes set, alpha=255");
    if (!SetWindowPos(
        m_hwnd,
        HWND_BOTTOM,
        0, 0, 0, 0,
        SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE))
    {
        LwLog(L"WallpaperWindow: initial SetWindowPos HWND_BOTTOM failed error=%lu", GetLastError());
    }
    else
    {
        LwLog(L"SetWindowPos HWND_BOTTOM");
    }

    // ربط النافذة بطبقة سطح المكتب:
    // - WorkerW: نافذة خلفية تابعة لمضيف سطح المكتب.
    // - Progman fallback: توضع في أسفل ترتيب النوافذ التابعة.
    SetLastError(0);
    HWND prevParent = SetParent(m_hwnd, m_workerW);
    const DWORD setParentErr = GetLastError();
    LwLog(L"WallpaperWindow: SetParent prev=%p host=%p GetLastError=%lu", prevParent, m_workerW, setParentErr);
    if (prevParent == nullptr && setParentErr != 0)
    {
        LwLog(L"WallpaperWindow: SetParent failed for 0x%p error=%lu", m_workerW, setParentErr);
        DestroyWindow(m_hwnd);
        m_hwnd = nullptr;
        return false;
    }

    // تحويل النمط من WS_POPUP إلى WS_CHILD بعد SetParent (لا يُجمع النمطان معاً)
    LONG_PTR style = GetWindowLongPtrW(m_hwnd, GWL_STYLE);
    style = (style & ~WS_POPUP) | WS_CHILD;
    SetWindowLongPtrW(m_hwnd, GWL_STYLE, style);

    // تحويل إحداثيات الشاشة إلى نظام إحداثيات النافذة الأم المحلي
    RECT localRect = m_monitorBounds;
    MapWindowPoints(nullptr, m_workerW, reinterpret_cast<LPPOINT>(&localRect), 2);

    UINT positionFlags = SWP_NOACTIVATE | SWP_FRAMECHANGED | SWP_SHOWWINDOW;
    HWND insertAfter = nullptr;

    if (m_parentIsProgman)
    {
        // الإدراج مباشرة بعد DefView: أي فوق خلفية سطح المكتب وأسفل الأيقونات
        insertAfter = m_desktopInsertAfter != nullptr ? m_desktopInsertAfter : HWND_BOTTOM;
    }
    else
    {
        positionFlags |= SWP_NOZORDER;
    }

    if (!SetWindowPos(
        m_hwnd,
        insertAfter,
        localRect.left,
        localRect.top,
        m_width,
        m_height,
        positionFlags))
    {
        LwLog(L"WallpaperWindow: SetWindowPos failed error=%lu", GetLastError());
    }
    LwLog(
        L"WallpaperWindow: ShowWindow/SWP flags=0x%X insertAfter=%p local=(%ld,%ld) size=%dx%d visible=%d",
        positionFlags,
        insertAfter,
        localRect.left, localRect.top,
        m_width, m_height,
        IsWindowVisible(m_hwnd) ? 1 : 0
    );

    LwLog(
        L"WallpaperWindow: attached window 0x%p to parent 0x%p (raised=%d insertAfter=0x%p) %dx%d",
        m_hwnd,
        m_workerW,
        m_parentIsProgman ? 1 : 0,
        insertAfter,
        m_width,
        m_height
    );

    return true;
}

bool WallpaperWindow::UpdateLayout(
    const RECT& monitorBounds,
    const RECT& virtualBounds,
    DisplayMode displayMode)
{
    m_monitorBounds = monitorBounds;
    m_virtualBounds = virtualBounds;
    m_displayMode = displayMode;
    m_width = m_monitorBounds.right - m_monitorBounds.left;
    m_height = m_monitorBounds.bottom - m_monitorBounds.top;

    if (!m_hwnd || !IsWindow(m_hwnd) || m_width <= 0 || m_height <= 0)
    {
        return false;
    }

    RECT localRect = m_monitorBounds;
    MapWindowPoints(nullptr, m_workerW, reinterpret_cast<LPPOINT>(&localRect), 2);

    UINT positionFlags = SWP_NOACTIVATE | SWP_SHOWWINDOW;
    HWND insertAfter = nullptr;
    if (m_parentIsProgman)
    {
        insertAfter = m_desktopInsertAfter != nullptr ? m_desktopInsertAfter : HWND_BOTTOM;
    }
    else
    {
        positionFlags |= SWP_NOZORDER;
    }

    SetWindowPos(
        m_hwnd,
        insertAfter,
        localRect.left,
        localRect.top,
        m_width,
        m_height,
        positionFlags
    );

    // تغيير حجم سطح العرض عند تغير دقة الشاشة
    if (m_composition.IsReady())
    {
        if (!m_composition.Resize(m_width, m_height))
        {
            LwLog(L"WallpaperWindow: failed to resize DirectComposition layer to %dx%d", m_width, m_height);
        }
    }
    else
    {
        // المسار الاحتياطي GDI+ فقط
        DestroyBackBuffer();
        if (!CreateBackBuffer())
        {
            return false;
        }

        if (m_d2dTarget)
        {
            D2D1_SIZE_U newSize = D2D1::SizeU(
                static_cast<UINT32>(m_width),
                static_cast<UINT32>(m_height)
            );
            if (FAILED(m_d2dTarget->Resize(newSize)))
            {
                ReleaseD2DResources();
            }
        }
    }

    m_circleY = static_cast<float>(m_height) * 0.5f;
    m_circleX = (std::min)(m_circleX, static_cast<float>(m_width) - m_circleRadius);
    m_circleX = (std::max)(m_circleX, m_circleRadius);

    return true;
}

bool WallpaperWindow::CreateBackBuffer()
{
    if (!m_hwnd || m_width <= 0 || m_height <= 0)
    {
        return false;
    }

    HDC windowDC = GetDC(m_hwnd);
    if (!windowDC)
    {
        return false;
    }

    m_memDC = CreateCompatibleDC(windowDC);
    m_backBuffer = CreateCompatibleBitmap(windowDC, m_width, m_height);
    ReleaseDC(m_hwnd, windowDC);

    if (!m_memDC || !m_backBuffer)
    {
        DestroyBackBuffer();
        return false;
    }

    m_oldBitmap = static_cast<HBITMAP>(SelectObject(m_memDC, m_backBuffer));
    return true;
}

void WallpaperWindow::DestroyBackBuffer()
{
    if (m_memDC)
    {
        if (m_oldBitmap)
        {
            SelectObject(m_memDC, m_oldBitmap);
            m_oldBitmap = nullptr;
        }
        DeleteDC(m_memDC);
        m_memDC = nullptr;
    }

    if (m_backBuffer)
    {
        DeleteObject(m_backBuffer);
        m_backBuffer = nullptr;
    }
}

bool WallpaperWindow::EnsureD2DResources()
{
    if (m_d2dTarget)
    {
        return true;
    }

    if (!m_d2dFactory || !m_hwnd || m_width <= 0 || m_height <= 0)
    {
        return false;
    }

    // الجزء الحساس (Direct2D): إنشاء هدف رسم مرتبط بمقبض النافذة المدمجة مع WorkerW.
    // نضبط DPI على 96.0f لتطابق البكسلات الفيزيائية للنافذة مباشرةً.
    D2D1_RENDER_TARGET_PROPERTIES rtProps = D2D1::RenderTargetProperties(
        D2D1_RENDER_TARGET_TYPE_DEFAULT,
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_IGNORE),
        96.0f,
        96.0f
    );

    D2D1_HWND_RENDER_TARGET_PROPERTIES hwndProps = D2D1::HwndRenderTargetProperties(
        m_hwnd,
        D2D1::SizeU(static_cast<UINT32>(m_width), static_cast<UINT32>(m_height)),
        D2D1_PRESENT_OPTIONS_IMMEDIATELY
    );

    HRESULT hr = m_d2dFactory->CreateHwndRenderTarget(rtProps, hwndProps, &m_d2dTarget);
    return SUCCEEDED(hr) && m_d2dTarget;
}

void WallpaperWindow::ReleaseD2DResources()
{
    m_videoBitmap.Reset();
    m_d2dTarget.Reset();
    m_videoTexWidth = 0;
    m_videoTexHeight = 0;
    m_lastFrameId = 0;
}

D2D1_RECT_F WallpaperWindow::ComputeVideoSourceRect(uint32_t videoWidth, uint32_t videoHeight) const
{
    float vw = static_cast<float>(videoWidth);
    float vh = static_cast<float>(videoHeight);

    if (m_displayMode == DisplayMode::Span)
    {
        // حساب المساحة الافتراضية الكاملة لجميع الشاشات وقص الجزء الخاص بهذه الشاشة فقط
        float totalW = static_cast<float>((std::max)(1L, m_virtualBounds.right - m_virtualBounds.left));
        float totalH = static_cast<float>((std::max)(1L, m_virtualBounds.bottom - m_virtualBounds.top));

        float scale = (std::max)(totalW / vw, totalH / vh);
        float visW = totalW / scale;
        float visH = totalH / scale;
        float visLeft = (vw - visW) * 0.5f;
        float visTop = (vh - visH) * 0.5f;

        float u0 = static_cast<float>(m_monitorBounds.left - m_virtualBounds.left) / totalW;
        float u1 = static_cast<float>(m_monitorBounds.right - m_virtualBounds.left) / totalW;
        float v0 = static_cast<float>(m_monitorBounds.top - m_virtualBounds.top) / totalH;
        float v1 = static_cast<float>(m_monitorBounds.bottom - m_virtualBounds.top) / totalH;

        return D2D1::RectF(
            visLeft + u0 * visW,
            visTop + v0 * visH,
            visLeft + u1 * visW,
            visTop + v1 * visH
        );
    }

    // وضع Clone أو PerMonitor: ملء الشاشة الحالية مع الحفاظ على نسبة العرض إلى الارتفاع (Cover)
    float targetW = static_cast<float>((std::max)(1, m_width));
    float targetH = static_cast<float>((std::max)(1, m_height));
    float scale = (std::max)(targetW / vw, targetH / vh);
    float visW = targetW / scale;
    float visH = targetH / scale;
    float visLeft = (vw - visW) * 0.5f;
    float visTop = (vh - visH) * 0.5f;

    return D2D1::RectF(visLeft, visTop, visLeft + visW, visTop + visH);
}

void WallpaperWindow::Update(float deltaTime)
{
    if (!m_useVideoMode)
    {
        m_needsRender = true;
    }

    // نُبقي حركة الدائرة محدثة دائماً حتى يكون الانتقال الاحتياطي سلساً
    m_elapsedTime += deltaTime;
    m_circleX += m_speedX * deltaTime;

    if (m_circleX + m_circleRadius >= static_cast<float>(m_width))
    {
        m_circleX = static_cast<float>(m_width) - m_circleRadius;
        m_speedX = -std::fabs(m_speedX);
    }
    else if (m_circleX - m_circleRadius <= 0.0f)
    {
        m_circleX = m_circleRadius;
        m_speedX = std::fabs(m_speedX);
    }
}

void WallpaperWindow::Render()
{
    if (!m_hwnd || !IsWindow(m_hwnd))
    {
        return;
    }

    static uint64_t renderLogCount = 0;
    const bool shouldLog = renderLogCount < 20 || (renderLogCount % 300) == 0;
    ++renderLogCount;

    const bool wantVideo = m_useVideoMode && m_videoEngine &&
        !m_videoEngine->GetVideoPath().empty() && !m_videoEngine->HasError() &&
        m_videoEngine->GetFrameId() != 0;
    if (wantVideo && m_lastFrameId != m_videoEngine->GetFrameId())
    {
        m_needsRender = true;
    }
    if (shouldLog)
    {
        LwLog(
            L"Render: useVideoMode=%d wantVideo=%d needsRender=%d m_hwnd=%p comp=%d frameId=%llu",
            m_useVideoMode ? 1 : 0,
            wantVideo ? 1 : 0,
            m_needsRender ? 1 : 0,
            m_hwnd,
            m_composition.IsReady() ? 1 : 0,
            static_cast<unsigned long long>(m_videoEngine ? m_videoEngine->GetFrameId() : 0)
        );
    }
    if (wantVideo && !m_needsRender)
    {
        return;
    }

    // المسار الأساسي: DirectComposition (مرئي على كل إصدارات ويندوز 11 بما فيها 24H2+)
    if (m_composition.IsReady())
    {
        if (wantVideo)
        {
            RenderVideoComposition(true);
        }
        else
        {
            RenderCircleComposition();
        }
        return;
    }

    // خطة بديلة للأنظمة التي لا تدعم DirectComposition (أو عند فشل تهيئتها)
    if (wantVideo)
    {
        if (RenderVideoDirect2D(true))
        {
            return;
        }
    }

    RenderCircleGdiPlus();
}

void WallpaperWindow::RenderCircleComposition()
{
    ID2D1DeviceContext* context = m_composition.BeginFrame();
    if (!context)
    {
        return;
    }

    const float width = static_cast<float>(m_width);
    const float height = static_cast<float>(m_height);

    // خلفية متدرجة مطابقة لنمط GDI+ (12,18,36) -> (24,44,78)
    D2D1_GRADIENT_STOP gradientStops[2] = {};
    gradientStops[0].position = 0.0f;
    gradientStops[0].color = D2D1::ColorF(12.0f / 255.0f, 18.0f / 255.0f, 36.0f / 255.0f, 1.0f);
    gradientStops[1].position = 1.0f;
    gradientStops[1].color = D2D1::ColorF(24.0f / 255.0f, 44.0f / 255.0f, 78.0f / 255.0f, 1.0f);

    Microsoft::WRL::ComPtr<ID2D1GradientStopCollection> stopCollection;
    if (SUCCEEDED(context->CreateGradientStopCollection(gradientStops, 2, &stopCollection)))
    {
        const D2D1_LINEAR_GRADIENT_BRUSH_PROPERTIES brushProperties =
            D2D1::LinearGradientBrushProperties(D2D1::Point2F(0.0f, 0.0f), D2D1::Point2F(0.0f, height));

        Microsoft::WRL::ComPtr<ID2D1LinearGradientBrush> backgroundBrush;
        if (SUCCEEDED(context->CreateLinearGradientBrush(brushProperties, stopCollection.Get(), &backgroundBrush)))
        {
            context->FillRectangle(D2D1::RectF(0.0f, 0.0f, width, height), backgroundBrush.Get());
        }
    }

    const float pulse = 1.0f + 0.15f * std::sin(m_elapsedTime * 3.0f);
    const float glowRadius = m_circleRadius * 1.45f * pulse;

    Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> glowBrush;
    if (SUCCEEDED(context->CreateSolidColorBrush(D2D1::ColorF(56.0f / 255.0f, 189.0f / 255.0f, 248.0f / 255.0f, 65.0f / 255.0f), &glowBrush)))
    {
        context->FillEllipse(
            D2D1::Ellipse(D2D1::Point2F(m_circleX, m_circleY), glowRadius, glowRadius),
            glowBrush.Get()
        );
    }

    Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> circleBrush;
    if (SUCCEEDED(context->CreateSolidColorBrush(D2D1::ColorF(56.0f / 255.0f, 189.0f / 255.0f, 248.0f / 255.0f, 1.0f), &circleBrush)))
    {
        context->FillEllipse(
            D2D1::Ellipse(D2D1::Point2F(m_circleX, m_circleY), m_circleRadius, m_circleRadius),
            circleBrush.Get()
        );
    }

    Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> borderBrush;
    if (SUCCEEDED(context->CreateSolidColorBrush(D2D1::ColorF(224.0f / 255.0f, 242.0f / 255.0f, 254.0f / 255.0f, 200.0f / 255.0f), &borderBrush)))
    {
        context->DrawEllipse(
            D2D1::Ellipse(D2D1::Point2F(m_circleX, m_circleY), m_circleRadius, m_circleRadius),
            borderBrush.Get(),
            2.5f
        );
    }

    if (EnsureStatusTextFormat())
    {
        Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> textBrush;
        if (SUCCEEDED(context->CreateSolidColorBrush(D2D1::ColorF(226.0f / 255.0f, 232.0f / 255.0f, 240.0f / 255.0f, 150.0f / 255.0f), &textBrush)))
        {
            const wchar_t* statusText = L"LiveWallpaperMVP — Circle mode  |  Tray icon or Ctrl+Alt+Q to exit";
            context->DrawTextW(
                statusText,
                static_cast<UINT32>(wcslen(statusText)),
                m_statusTextFormat.Get(),
                D2D1::RectF(24.0f, 18.0f, width - 24.0f, 60.0f),
                textBrush.Get()
            );
        }
    }

    m_composition.EndFrame();
}

void WallpaperWindow::RenderVideoComposition(bool uploadNewFrame)
{
    ID2D1DeviceContext* context = m_composition.BeginFrame();
    if (!context)
    {
        return;
    }

    context->Clear(D2D1::ColorF(0.04f, 0.06f, 0.12f, 1.0f));

    uint32_t videoWidth = 0;
    uint32_t videoHeight = 0;
    bool hasFrame = false;

    if (m_videoEngine)
    {
        if (uploadNewFrame)
        {
            hasFrame = m_videoEngine->ConsumeLatestFrame(
                m_lastFrameId,
                videoWidth,
                videoHeight,
                [this](IWICBitmap* bitmap, uint32_t width, uint32_t height)
                {
                    m_composition.UpdateVideoBitmap(bitmap, width, height);
                }
            );
        }
        else
        {
            videoWidth = m_composition.GetVideoWidth();
            videoHeight = m_composition.GetVideoHeight();
            hasFrame = (videoWidth > 0 && videoHeight > 0);
        }
    }

    if (hasFrame && videoWidth > 0 && videoHeight > 0)
    {
        const D2D1_RECT_F destination = D2D1::RectF(
            0.0f,
            0.0f,
            static_cast<float>(m_width),
            static_cast<float>(m_height)
        );
        const D2D1_RECT_F source = ComputeVideoSourceRect(videoWidth, videoHeight);
        m_composition.DrawVideoBitmap(destination, source);
    }

    m_composition.EndFrame();
    m_needsRender = false;
}

bool WallpaperWindow::EnsureStatusTextFormat()
{
    if (m_statusTextFormat)
    {
        return true;
    }

    IDWriteFactory* factory = m_composition.GetDWriteFactory();
    if (!factory)
    {
        return false;
    }

    const HRESULT hr = factory->CreateTextFormat(
        L"Segoe UI",
        nullptr,
        DWRITE_FONT_WEIGHT_NORMAL,
        DWRITE_FONT_STYLE_NORMAL,
        DWRITE_FONT_STRETCH_NORMAL,
        15.0f,
        L"",
        &m_statusTextFormat
    );

    return SUCCEEDED(hr) && m_statusTextFormat;
}

bool WallpaperWindow::RenderVideoDirect2D(bool uploadNewFrame)
{
    if (!EnsureD2DResources())
    {
        return false;
    }

    uint32_t videoW = 0;
    uint32_t videoH = 0;
    bool hasFrame = false;

    if (m_videoEngine)
    {
        if (uploadNewFrame)
        {
            hasFrame = m_videoEngine->ConsumeLatestFrame(
                m_lastFrameId,
                videoW,
                videoH,
                [this](IWICBitmap* bitmap, uint32_t width, uint32_t height)
                {
                    if (!m_videoBitmap || m_videoTexWidth != width || m_videoTexHeight != height)
                    {
                        m_videoBitmap.Reset();
                        HRESULT hr = S_OK;
                        if (!m_wicFactory)
                        {
                            hr = CoCreateInstance(
                                CLSID_WICImagingFactory,
                                nullptr,
                                CLSCTX_INPROC_SERVER,
                                IID_PPV_ARGS(&m_wicFactory)
                            );
                        }

                        Microsoft::WRL::ComPtr<IWICFormatConverter> converter;
                        if (SUCCEEDED(hr))
                        {
                            hr = m_wicFactory->CreateFormatConverter(&converter);
                        }
                        if (SUCCEEDED(hr))
                        {
                            hr = converter->Initialize(
                                bitmap,
                                GUID_WICPixelFormat32bppPBGRA,
                                WICBitmapDitherTypeNone,
                                nullptr,
                                0.0,
                                WICBitmapPaletteTypeCustom
                            );
                        }
                        const D2D1_BITMAP_PROPERTIES bmpProps = D2D1::BitmapProperties(
                            D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED),
                            96.0f,
                            96.0f
                        );
                        if (SUCCEEDED(hr))
                        {
                            hr = m_d2dTarget->CreateBitmapFromWicBitmap(
                                converter.Get(),
                                &bmpProps,
                                &m_videoBitmap
                            );
                        }
                        if (SUCCEEDED(hr))
                        {
                            m_videoTexWidth = width;
                            m_videoTexHeight = height;
                        }
                        else
                        {
                            LwLog(L"WallpaperWindow: WIC frame conversion or D2D bitmap creation failed hr=0x%08lX", static_cast<unsigned long>(hr));
                        }
                    }
                    else
                    {
                        WICRect rect = { 0, 0, static_cast<INT>(width), static_cast<INT>(height) };
                        Microsoft::WRL::ComPtr<IWICBitmapLock> lock;
                        if (SUCCEEDED(bitmap->Lock(&rect, WICBitmapLockRead, &lock)))
                        {
                            UINT bufferSize = 0;
                            UINT stride = 0;
                            BYTE* data = nullptr;
                            if (SUCCEEDED(lock->GetStride(&stride)) &&
                                SUCCEEDED(lock->GetDataPointer(&bufferSize, &data)) && data)
                            {
                                m_videoBitmap->CopyFromMemory(nullptr, data, stride);
                            }
                        }
                    }
                }
            );
        }
        else if (m_videoBitmap && m_videoTexWidth > 0 && m_videoTexHeight > 0)
        {
            videoW = m_videoTexWidth;
            videoH = m_videoTexHeight;
            hasFrame = true;
        }
    }

    // إذا لم يصل الإطار الأول بعد من Media Foundation ننتظر برسم خلفية داكنة مؤقتة بدون كسر الوضع
    m_d2dTarget->BeginDraw();
    m_d2dTarget->Clear(D2D1::ColorF(0.04f, 0.06f, 0.12f, 1.0f));

    if (hasFrame && m_videoBitmap && videoW > 0 && videoH > 0)
    {
        D2D1_RECT_F destRect = D2D1::RectF(
            0.0f,
            0.0f,
            static_cast<float>(m_width),
            static_cast<float>(m_height)
        );
        D2D1_RECT_F srcRect = ComputeVideoSourceRect(videoW, videoH);

        m_d2dTarget->DrawBitmap(
            m_videoBitmap.Get(),
            destRect,
            1.0f,
            D2D1_BITMAP_INTERPOLATION_MODE_LINEAR,
            srcRect
        );
    }

    HRESULT hr = m_d2dTarget->EndDraw();
    m_needsRender = false;
    if (hr == D2DERR_RECREATE_TARGET)
    {
        ReleaseD2DResources();
    }

    return true;
}

void WallpaperWindow::RenderCircleGdiPlus()
{
    if (!m_memDC)
    {
        return;
    }

    {
        Gdiplus::Graphics graphics(m_memDC);
        graphics.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
        graphics.SetTextRenderingHint(Gdiplus::TextRenderingHintAntiAlias);

        Gdiplus::LinearGradientBrush bgBrush(
            Gdiplus::Point(0, 0),
            Gdiplus::Point(0, m_height),
            Gdiplus::Color(255, 12, 18, 36),
            Gdiplus::Color(255, 24, 44, 78)
        );
        graphics.FillRectangle(&bgBrush, 0, 0, m_width, m_height);

        float pulse = 1.0f + 0.15f * std::sinf(m_elapsedTime * 3.0f);
        float glowRadius = m_circleRadius * 1.45f * pulse;

        Gdiplus::SolidBrush glowBrush(Gdiplus::Color(65, 56, 189, 248));
        graphics.FillEllipse(
            &glowBrush,
            m_circleX - glowRadius,
            m_circleY - glowRadius,
            glowRadius * 2.0f,
            glowRadius * 2.0f
        );

        Gdiplus::SolidBrush circleBrush(Gdiplus::Color(255, 56, 189, 248));
        graphics.FillEllipse(
            &circleBrush,
            m_circleX - m_circleRadius,
            m_circleY - m_circleRadius,
            m_circleRadius * 2.0f,
            m_circleRadius * 2.0f
        );

        Gdiplus::Pen borderPen(Gdiplus::Color(200, 224, 242, 254), 2.5f);
        graphics.DrawEllipse(
            &borderPen,
            m_circleX - m_circleRadius,
            m_circleY - m_circleRadius,
            m_circleRadius * 2.0f,
            m_circleRadius * 2.0f
        );

        Gdiplus::FontFamily fontFamily(L"Segoe UI");
        Gdiplus::Font font(&fontFamily, 14.0f, Gdiplus::FontStyleRegular, Gdiplus::UnitPixel);
        Gdiplus::SolidBrush textBrush(Gdiplus::Color(150, 226, 232, 240));
        graphics.DrawString(
            L"LiveWallpaperMVP (Circle Fallback)  |  Right-Click Tray Icon or Ctrl+Alt+Q",
            -1,
            &font,
            Gdiplus::PointF(24.0f, 18.0f),
            &textBrush
        );
    }

    HDC windowDC = GetDC(m_hwnd);
    if (windowDC)
    {
        BitBlt(windowDC, 0, 0, m_width, m_height, m_memDC, 0, 0, SRCCOPY);
        ReleaseDC(m_hwnd, windowDC);
    }
}

void WallpaperWindow::Shutdown()
{
    if (m_cleanedUp)
    {
        return;
    }
    m_cleanedUp = true;

    m_statusTextFormat.Reset();
    m_composition.Shutdown();

    ReleaseD2DResources();
    m_wicFactory.Reset();
    m_videoEngine.reset();

    if (m_hwnd && IsWindow(m_hwnd))
    {
        ShowWindow(m_hwnd, SW_HIDE);
        SetParent(m_hwnd, nullptr);
        DestroyWindow(m_hwnd);
        m_hwnd = nullptr;
    }

    DestroyBackBuffer();
}

LRESULT CALLBACK WallpaperWindow::WindowProc(HWND hwnd, UINT uMsg, WPARAM wParam, LPARAM lParam)
{
    WallpaperWindow* self = nullptr;

    if (uMsg == WM_NCCREATE)
    {
        auto* createStruct = reinterpret_cast<CREATESTRUCTW*>(lParam);
        self = reinterpret_cast<WallpaperWindow*>(createStruct->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        self->m_hwnd = hwnd;
    }
    else
    {
        self = reinterpret_cast<WallpaperWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    }

    if (self)
    {
        return self->HandleMessage(uMsg, wParam, lParam);
    }

    return DefWindowProcW(hwnd, uMsg, wParam, lParam);
}

LRESULT WallpaperWindow::HandleMessage(UINT uMsg, WPARAM wParam, LPARAM lParam)
{
    switch (uMsg)
    {
    case WM_ERASEBKGND:
        return 1;

    case WM_PAINT:
    {
        // مع DirectComposition لا يوجد محتوى GDI لإعادة رسمه؛ نُفرغ الرسالة فقط.
        PAINTSTRUCT ps = {};
        HDC hdc = BeginPaint(m_hwnd, &ps);

        if (!m_composition.IsReady())
        {
            if (m_useVideoMode && m_videoEngine && !m_videoEngine->HasError())
            {
                RenderVideoDirect2D(false);
            }
            else if (m_memDC)
            {
                BitBlt(hdc, 0, 0, m_width, m_height, m_memDC, 0, 0, SRCCOPY);
            }
        }

        EndPaint(m_hwnd, &ps);
        return 0;
    }

    case WM_DESTROY:
        m_hwnd = nullptr;
        return 0;

    default:
        break;
    }

    return DefWindowProcW(m_hwnd, uMsg, wParam, lParam);
}
