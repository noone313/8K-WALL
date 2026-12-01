#pragma once

#include <windows.h>
#include <d3d11.h>
#include <d2d1_1.h>
#include <dcomp.h>
#include <dwrite.h>
#include <dxgi1_2.h>
#include <wincodec.h>
#include <wrl/client.h>

#include <cstdint>

// طبقة عرض تعتمد على DirectComposition + Direct3D 11 + Direct2D.
//
// لماذا لا يكفي GDI/BitBlt؟
// على ويندوز 11 24H2+ (بناء 26100 وما بعده) أصبحت نافذة Progman تُنشأ بنمط
// WS_EX_NOREDIRECTIONBITMAP، وأصبحت SHELLDLL_DefView نافذة طبقة (layered) تابعة لها،
// بينما يرسم النظام خلفية سطح المكتب عبر WorkerW مرئي (visual layer).
// في هذا التخطيط لا يتم تركيب (compose) أي محتوى GDI مرسوم في نافذة تابعة لـ Progman،
// لذلك ينجح BitBlt ويُعيد 1 لكن لا يظهر شيء على سطح المكتب إطلاقاً.
// الحل هو ربط هدف DirectComposition بالنافذة وتمرير swap chain من نوع flip-model،
// وهو نفس الأسلوب الذي يستخدمه النظام نفسه في طبقة سطح المكتب.
class CompositionRenderer
{
public:
    CompositionRenderer() = default;
    ~CompositionRenderer();

    CompositionRenderer(const CompositionRenderer&) = delete;
    CompositionRenderer& operator=(const CompositionRenderer&) = delete;

    // إنشاء جهاز D3D11 + swap chain + هدف DirectComposition + جهاز Direct2D
    bool Initialize(HWND hwnd, int width, int height);
    bool EnableDirectComposition();
    void Shutdown();

    bool IsReady() const { return m_swapChain != nullptr && m_d2dContext != nullptr; }
    IDCompositionDevice* GetDirectCompositionDevice() const { return m_dcompDevice.Get(); }
    IDCompositionVisual* GetCompositionRootVisual() const { return m_dcompVisual.Get(); }

    // إعادة إنشاء المخزن المؤقت بعد تغيّر حجم/دقة الشاشة
    bool Resize(int width, int height);

    // بدء الإطار: يُرجع سياق Direct2D جاهزاً للرسم (أو nullptr عند الفشل)
    ID2D1DeviceContext* BeginFrame();

    // إنهاء الرسم وعرض الإطار على سطح المكتب
    bool EndFrame();

    // رفع إطار فيديو WIC إلى نسيج على وحدة الرسوميات
    bool UpdateVideoBitmap(IWICBitmap* bitmap, uint32_t width, uint32_t height);

    // رسم آخر إطار فيديو مرفوع داخل المستطيل الهدف مع مستطيل مصدر (لل spotting في وضع Span)
    bool DrawVideoBitmap(const D2D1_RECT_F& destination, const D2D1_RECT_F& source);

    uint32_t GetVideoWidth() const { return m_videoWidth; }
    uint32_t GetVideoHeight() const { return m_videoHeight; }

    IDWriteFactory* GetDWriteFactory() const { return m_dwriteFactory.Get(); }

private:
    bool CreateDeviceAndSwapChain(HWND hwnd, int width, int height);
    bool CreateCompositionTarget(HWND hwnd);
    bool CreateD2DResources();
    bool CreateFrameTarget();
    void ReleaseFrameTarget();

private:
    HWND m_hwnd = nullptr;
    int m_width = 0;
    int m_height = 0;

    Microsoft::WRL::ComPtr<ID3D11Device> m_d3dDevice;
    Microsoft::WRL::ComPtr<ID3D11DeviceContext> m_d3dContext;
    Microsoft::WRL::ComPtr<IDXGISwapChain1> m_swapChain;

    Microsoft::WRL::ComPtr<IDCompositionDevice> m_dcompDevice;
    Microsoft::WRL::ComPtr<IDCompositionTarget> m_dcompTarget;
    Microsoft::WRL::ComPtr<IDCompositionVisual> m_dcompVisual;

    Microsoft::WRL::ComPtr<ID2D1Factory1> m_d2dFactory;
    Microsoft::WRL::ComPtr<ID2D1Device> m_d2dDevice;
    Microsoft::WRL::ComPtr<ID2D1DeviceContext> m_d2dContext;
    Microsoft::WRL::ComPtr<ID2D1Bitmap1> m_frameTarget;
    Microsoft::WRL::ComPtr<IWICImagingFactory> m_wicFactory;

    Microsoft::WRL::ComPtr<ID2D1Bitmap> m_videoBitmap;
    uint32_t m_videoWidth = 0;
    uint32_t m_videoHeight = 0;

    Microsoft::WRL::ComPtr<IDWriteFactory> m_dwriteFactory;

    bool m_inFrame = false;
};
