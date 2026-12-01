#include "CompositionRenderer.h"
#include "Log.h"

#include <d2d1_1helper.h>
#include <d3d11.h>

using Microsoft::WRL::ComPtr;

CompositionRenderer::~CompositionRenderer()
{
    Shutdown();
}

bool CompositionRenderer::Initialize(HWND hwnd, int width, int height)
{
    Shutdown();

    m_hwnd = hwnd;
    m_width = width;
    m_height = height;

    LwLog(L"CompositionRenderer::Initialize: hwnd=%p %dx%d", hwnd, width, height);
    if (!hwnd || !IsWindow(hwnd) || width <= 0 || height <= 0)
    {
        LwLog(L"CompositionRenderer: invalid parameters hwnd=%p %dx%d", hwnd, width, height);
        return false;
    }

    if (!CreateDeviceAndSwapChain(hwnd, width, height))
    {
        Shutdown();
        return false;
    }

    if (!CreateD2DResources())
    {
        Shutdown();
        return false;
    }

    LwLog(
        L"CompositionRenderer: ready hwnd=%p %dx%d (D3D11 + Direct2D; DirectComposition disabled) swapChain=%p",
        hwnd,
        width,
        height,
        m_swapChain.Get()
    );
    return true;
}

bool CompositionRenderer::CreateDeviceAndSwapChain(HWND hwnd, int width, int height)
{
    UINT deviceFlags = D3D11_CREATE_DEVICE_BGRA_SUPPORT;
    const D3D_FEATURE_LEVEL featureLevels[] = {
        D3D_FEATURE_LEVEL_11_1,
        D3D_FEATURE_LEVEL_11_0,
        D3D_FEATURE_LEVEL_10_1,
        D3D_FEATURE_LEVEL_10_0
    };
    D3D_FEATURE_LEVEL obtainedLevel = D3D_FEATURE_LEVEL_10_0;

    HRESULT hr = D3D11CreateDevice(
        nullptr,
        D3D_DRIVER_TYPE_HARDWARE,
        nullptr,
        deviceFlags,
        featureLevels,
        static_cast<UINT>(_countof(featureLevels)),
        D3D11_SDK_VERSION,
        &m_d3dDevice,
        &obtainedLevel,
        &m_d3dContext
    );

    if (FAILED(hr))
    {
        LwLog(L"CompositionRenderer: D3D11CreateDevice failed hr=0x%08lX", static_cast<unsigned long>(hr));
        return false;
    }

    ComPtr<IDXGIDevice> dxgiDevice;
    hr = m_d3dDevice.As(&dxgiDevice);
    if (FAILED(hr))
    {
        LwLog(L"CompositionRenderer: failed to get IDXGIDevice hr=0x%08lX", static_cast<unsigned long>(hr));
        return false;
    }

    ComPtr<IDXGIAdapter> adapter;
    hr = dxgiDevice->GetAdapter(&adapter);
    if (FAILED(hr))
    {
        LwLog(L"CompositionRenderer: GetAdapter failed hr=0x%08lX", static_cast<unsigned long>(hr));
        return false;
    }

    ComPtr<IDXGIFactory2> factory;
    hr = adapter->GetParent(IID_PPV_ARGS(&factory));
    if (FAILED(hr))
    {
        LwLog(L"CompositionRenderer: failed to get IDXGIFactory2 hr=0x%08lX", static_cast<unsigned long>(hr));
        return false;
    }

    DXGI_SWAP_CHAIN_DESC1 desc = {};
    desc.Width = static_cast<UINT>(width);
    desc.Height = static_cast<UINT>(height);
    desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    desc.Stereo = FALSE;
    desc.SampleDesc.Count = 1;
    desc.SampleDesc.Quality = 0;
    desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    desc.BufferCount = 2;
    desc.Scaling = DXGI_SCALING_STRETCH;
    desc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
    desc.AlphaMode = DXGI_ALPHA_MODE_IGNORE;
    desc.Flags = 0;

    hr = factory->CreateSwapChainForHwnd(m_d3dDevice.Get(), hwnd, &desc, nullptr, nullptr, &m_swapChain);
    if (FAILED(hr))
    {
        LwLog(L"CompositionRenderer: CreateSwapChainForHwnd failed hr=0x%08lX", static_cast<unsigned long>(hr));
        return false;
    }

    LwLog(L"CompositionRenderer: created D3D11 device (feature level 0x%X) and flip-model swap chain", static_cast<unsigned>(obtainedLevel));
    return true;
}

bool CompositionRenderer::CreateCompositionTarget(HWND hwnd)
{
    ComPtr<IDXGIDevice> dxgiDevice;
    HRESULT hr = m_d3dDevice.As(&dxgiDevice);
    if (FAILED(hr))
    {
        return false;
    }

    // الجزء الحساس: ربط هدف DirectComposition بمقبض النافذة.
    // هذا هو ما يجعل المحتوى مرئياً على سطح المكتب بعد إزالة سطح إعادة التوجيه من Progman.
    hr = DCompositionCreateDevice(dxgiDevice.Get(), IID_PPV_ARGS(&m_dcompDevice));
    if (FAILED(hr))
    {
        LwLog(L"CompositionRenderer: DCompositionCreateDevice failed hr=0x%08lX", static_cast<unsigned long>(hr));
        return false;
    }

    hr = m_dcompDevice->CreateTargetForHwnd(hwnd, TRUE, &m_dcompTarget);
    if (FAILED(hr))
    {
        LwLog(L"CompositionRenderer: CreateTargetForHwnd failed hr=0x%08lX", static_cast<unsigned long>(hr));
        return false;
    }

    hr = m_dcompDevice->CreateVisual(&m_dcompVisual);
    if (FAILED(hr))
    {
        LwLog(L"CompositionRenderer: CreateVisual failed hr=0x%08lX", static_cast<unsigned long>(hr));
        return false;
    }

    hr = m_dcompVisual->SetContent(m_swapChain.Get());
    if (FAILED(hr))
    {
        LwLog(L"CompositionRenderer: SetContent failed hr=0x%08lX", static_cast<unsigned long>(hr));
        return false;
    }

    hr = m_dcompTarget->SetRoot(m_dcompVisual.Get());
    if (FAILED(hr))
    {
        LwLog(L"CompositionRenderer: SetRoot failed hr=0x%08lX", static_cast<unsigned long>(hr));
        return false;
    }

    hr = m_dcompDevice->Commit();
    LwLog(L"CompositionRenderer: DComp initial Commit hr=0x%08lX", static_cast<unsigned long>(hr));
    if (FAILED(hr))
    {
        LwLog(L"CompositionRenderer: Commit failed hr=0x%08lX", static_cast<unsigned long>(hr));
        return false;
    }

    return true;
}

bool CompositionRenderer::CreateD2DResources()
{
    D2D1_FACTORY_OPTIONS options = {};
    HRESULT hr = D2D1CreateFactory(
        D2D1_FACTORY_TYPE_SINGLE_THREADED,
        __uuidof(ID2D1Factory1),
        &options,
        reinterpret_cast<void**>(m_d2dFactory.GetAddressOf())
    );
    if (FAILED(hr))
    {
        LwLog(L"CompositionRenderer: D2D1CreateFactory(1) failed hr=0x%08lX", static_cast<unsigned long>(hr));
        return false;
    }

    ComPtr<IDXGIDevice> dxgiDevice;
    hr = m_d3dDevice.As(&dxgiDevice);
    if (FAILED(hr))
    {
        return false;
    }

    hr = m_d2dFactory->CreateDevice(dxgiDevice.Get(), &m_d2dDevice);
    if (FAILED(hr))
    {
        LwLog(L"CompositionRenderer: ID2D1Factory1::CreateDevice failed hr=0x%08lX", static_cast<unsigned long>(hr));
        return false;
    }

    hr = m_d2dDevice->CreateDeviceContext(D2D1_DEVICE_CONTEXT_OPTIONS_NONE, &m_d2dContext);
    if (FAILED(hr))
    {
        LwLog(L"CompositionRenderer: CreateDeviceContext failed hr=0x%08lX", static_cast<unsigned long>(hr));
        return false;
    }

    // وحدات بكسل فيزيائية: DirectComposition يركّب الهدف 1:1 مع النافذة
    m_d2dContext->SetDpi(96.0f, 96.0f);
    m_d2dContext->SetUnitMode(D2D1_UNIT_MODE_PIXELS);
    m_d2dContext->SetAntialiasMode(D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
    m_d2dContext->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);

    // DWrite اختياري (لرسم سطر المعلومات)، فشله لا يمنع العرض
    hr = DWriteCreateFactory(
        DWRITE_FACTORY_TYPE_SHARED,
        __uuidof(IDWriteFactory),
        reinterpret_cast<IUnknown**>(m_dwriteFactory.GetAddressOf())
    );
    if (FAILED(hr))
    {
        LwLog(L"CompositionRenderer: warning - DWriteCreateFactory failed hr=0x%08lX (text will be omitted)", static_cast<unsigned long>(hr));
    }

    return true;
}

ID2D1DeviceContext* CompositionRenderer::BeginFrame()
{
    if (!IsReady() || m_inFrame)
    {
        static uint64_t s = 0;
        if (s < 20) { ++s; LwLog(L"BeginFrame: skipped ready=%d inFrame=%d", IsReady() ? 1 : 0, m_inFrame ? 1 : 0); }
        return nullptr;
    }

    if (!CreateFrameTarget())
    {
        LwLog(L"BeginFrame: CreateFrameTarget failed");
        return nullptr;
    }

    m_d2dContext->BeginDraw();
    m_inFrame = true;
    static uint64_t ok = 0;
    if (ok < 20 || (ok % 300) == 0) { LwLog(L"BeginFrame: ok=%llu", static_cast<unsigned long long>(ok)); }
    ++ok;
    return m_d2dContext.Get();
}

bool CompositionRenderer::CreateFrameTarget()
{
    m_d2dContext->SetTarget(nullptr);
    m_frameTarget.Reset();

    ComPtr<IDXGISurface> surface;
    HRESULT hr = m_swapChain->GetBuffer(0, IID_PPV_ARGS(&surface));
    if (FAILED(hr))
    {
        LwLog(L"CompositionRenderer: GetBuffer(0) failed hr=0x%08lX", static_cast<unsigned long>(hr));
        return false;
    }

    D2D1_BITMAP_PROPERTIES1 properties = D2D1::BitmapProperties1(
        D2D1_BITMAP_OPTIONS_TARGET | D2D1_BITMAP_OPTIONS_CANNOT_DRAW,
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_IGNORE),
        96.0f,
        96.0f
    );

    hr = m_d2dContext->CreateBitmapFromDxgiSurface(surface.Get(), &properties, &m_frameTarget);
    if (FAILED(hr))
    {
        LwLog(L"CompositionRenderer: CreateBitmapFromDxgiSurface failed hr=0x%08lX", static_cast<unsigned long>(hr));
        return false;
    }

    m_d2dContext->SetTarget(m_frameTarget.Get());
    return true;
}

bool CompositionRenderer::EndFrame()
{
    if (!m_inFrame || !m_d2dContext || !m_swapChain)
    {
        return false;
    }

    const HRESULT drawResult = m_d2dContext->EndDraw();
    m_inFrame = false;

    m_d2dContext->SetTarget(nullptr);
    m_frameTarget.Reset();

    if (FAILED(drawResult))
    {
        LwLog(L"CompositionRenderer: EndDraw failed hr=0x%08lX", static_cast<unsigned long>(drawResult));
    }

    const HRESULT presentResult = m_swapChain->Present(0, DXGI_PRESENT_DO_NOT_WAIT);
    HRESULT commitResult = S_OK;
    if (presentResult == DXGI_ERROR_WAS_STILL_DRAWING)
    {
        static uint64_t s = 0; if (s < 20 || (s % 300) == 0) LwLog(L"EndFrame: draw=0x%08lX present=STILL_DRAWING", static_cast<unsigned long>(drawResult));
        ++s;
        return SUCCEEDED(drawResult);
    }
    if (FAILED(presentResult))
    {
        LwLog(L"CompositionRenderer: Present failed hr=0x%08lX", static_cast<unsigned long>(presentResult));
    }

    if (m_dcompDevice)
    {
        commitResult = m_dcompDevice->Commit();
        if (FAILED(commitResult))
        {
            LwLog(L"CompositionRenderer: Commit failed hr=0x%08lX", static_cast<unsigned long>(commitResult));
        }
    }

    static uint64_t e = 0;
    if (e < 20 || (e % 300) == 0)
    {
        if (m_dcompDevice)
        {
            LwLog(L"EndFrame: draw=0x%08lX present=0x%08lX commit=0x%08lX",
                static_cast<unsigned long>(drawResult),
                static_cast<unsigned long>(presentResult),
                static_cast<unsigned long>(commitResult));
        }
        else
        {
            LwLog(L"EndFrame: draw=0x%08lX present=0x%08lX DirectComposition=disabled",
                static_cast<unsigned long>(drawResult),
                static_cast<unsigned long>(presentResult));
        }
    }
    ++e;
    return SUCCEEDED(drawResult) && SUCCEEDED(presentResult);
}

bool CompositionRenderer::UpdateVideoBitmap(IWICBitmap* bitmap, uint32_t width, uint32_t height)
{
    if (!m_d2dContext || !bitmap || width == 0 || height == 0)
    {
        return false;
    }

    if (m_videoBitmap && m_videoWidth == width && m_videoHeight == height)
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
                return SUCCEEDED(m_videoBitmap->CopyFromMemory(nullptr, data, stride));
            }
        }
        return false;
    }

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
        if (FAILED(hr))
        {
            LwLog(L"CompositionRenderer: WIC factory creation failed hr=0x%08lX", static_cast<unsigned long>(hr));
            return false;
        }
    }

    Microsoft::WRL::ComPtr<IWICFormatConverter> converter;
    hr = m_wicFactory->CreateFormatConverter(&converter);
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
    if (FAILED(hr))
    {
        LwLog(L"CompositionRenderer: WIC frame conversion to 32bppPBGRA failed hr=0x%08lX", static_cast<unsigned long>(hr));
        return false;
    }

    const D2D1_BITMAP_PROPERTIES properties = D2D1::BitmapProperties(
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED),
        96.0f,
        96.0f
    );
    hr = m_d2dContext->CreateBitmapFromWicBitmap(converter.Get(), &properties, &m_videoBitmap);
    if (FAILED(hr))
    {
        LwLog(L"CompositionRenderer: failed to create video bitmap from converted WIC frame hr=0x%08lX", static_cast<unsigned long>(hr));
        m_videoWidth = 0;
        m_videoHeight = 0;
        return false;
    }

    m_videoWidth = width;
    m_videoHeight = height;
    return true;
}

bool CompositionRenderer::DrawVideoBitmap(const D2D1_RECT_F& destination, const D2D1_RECT_F& source)
{
    if (!m_inFrame || !m_d2dContext || !m_videoBitmap)
    {
        return false;
    }

    m_d2dContext->DrawBitmap(
        m_videoBitmap.Get(),
        destination,
        1.0f,
        D2D1_INTERPOLATION_MODE_LINEAR,
        source
    );
    return true;
}

bool CompositionRenderer::Resize(int width, int height)
{
    if (!m_swapChain || width <= 0 || height <= 0)
    {
        return false;
    }

    if (m_inFrame)
    {
        return false;
    }

    m_d2dContext->SetTarget(nullptr);
    m_frameTarget.Reset();
    m_videoBitmap.Reset();

    const HRESULT hr = m_swapChain->ResizeBuffers(
        2,
        static_cast<UINT>(width),
        static_cast<UINT>(height),
        DXGI_FORMAT_B8G8R8A8_UNORM,
        0
    );

    if (FAILED(hr))
    {
        LwLog(L"CompositionRenderer: ResizeBuffers failed %dx%d hr=0x%08lX", width, height, static_cast<unsigned long>(hr));
        return false;
    }

    m_width = width;
    m_height = height;
    return true;
}

void CompositionRenderer::ReleaseFrameTarget()
{
    if (m_d2dContext)
    {
        m_d2dContext->SetTarget(nullptr);
    }
    m_frameTarget.Reset();
}

void CompositionRenderer::Shutdown()
{
    m_inFrame = false;

    ReleaseFrameTarget();

    m_videoBitmap.Reset();
    m_wicFactory.Reset();
    m_videoWidth = 0;
    m_videoHeight = 0;

    m_d2dContext.Reset();
    m_d2dDevice.Reset();
    m_d2dFactory.Reset();
    m_dwriteFactory.Reset();

    m_dcompVisual.Reset();
    m_dcompTarget.Reset();
    m_dcompDevice.Reset();

    m_swapChain.Reset();
    m_d3dContext.Reset();
    m_d3dDevice.Reset();

    m_hwnd = nullptr;
    m_width = 0;
    m_height = 0;
}
