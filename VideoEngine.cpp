#include "VideoEngine.h"

#include <dxgiformat.h>
#include <mferror.h>

// ---------------- MediaEngineCallback ----------------

STDMETHODIMP MediaEngineCallback::QueryInterface(REFIID riid, void** ppv)
{
    if (!ppv)
    {
        return E_POINTER;
    }

    if (riid == __uuidof(IUnknown) || riid == __uuidof(IMFMediaEngineNotify))
    {
        *ppv = static_cast<IMFMediaEngineNotify*>(this);
        AddRef();
        return S_OK;
    }

    *ppv = nullptr;
    return E_NOINTERFACE;
}

STDMETHODIMP_(ULONG) MediaEngineCallback::AddRef()
{
    return static_cast<ULONG>(InterlockedIncrement(&m_refCount));
}

STDMETHODIMP_(ULONG) MediaEngineCallback::Release()
{
    ULONG count = static_cast<ULONG>(InterlockedDecrement(&m_refCount));
    if (count == 0)
    {
        delete this;
    }
    return count;
}

STDMETHODIMP MediaEngineCallback::EventNotify(DWORD event, DWORD_PTR param1, DWORD param2)
{
    std::lock_guard<std::recursive_mutex> lock(m_ownerMutex);
    if (m_owner)
    {
        m_owner->OnMediaEvent(event, param1, param2);
    }
    return S_OK;
}

void MediaEngineCallback::DetachOwner()
{
    std::lock_guard<std::recursive_mutex> lock(m_ownerMutex);
    m_owner = nullptr;
}

// ---------------- VideoEngine ----------------

VideoEngine::~VideoEngine()
{
    Shutdown();
}

bool VideoEngine::Initialize(const std::wstring& videoPath, bool muted)
{
    Shutdown();

    if (videoPath.empty() || GetFileAttributesW(videoPath.c_str()) == INVALID_FILE_ATTRIBUTES)
    {
        m_hasError = true;
        return false;
    }

    m_videoPath = videoPath;
    m_isMuted = muted;
    m_hasError = false;
    m_isReady = false;
    m_isPaused = false;

    // 1. تهيئة منصة Media Foundation (تستخدم عداد مراجع داخلي على مستوى العملية)
    HRESULT hr = MFStartup(MF_VERSION);
    if (FAILED(hr))
    {
        m_hasError = true;
        return false;
    }
    m_mfStarted = true;

    // 2. إنشاء مصنع WIC لتحويل إطارات الفيديو إلى Bitmap قابلة للقراءة في Direct2D
    hr = CoCreateInstance(
        CLSID_WICImagingFactory,
        nullptr,
        CLSCTX_INPROC_SERVER,
        IID_PPV_ARGS(&m_wicFactory)
    );
    if (FAILED(hr))
    {
        Shutdown();
        m_hasError = true;
        return false;
    }

    // 3. إنشاء مصنع IMFMediaEngine
    Microsoft::WRL::ComPtr<IMFMediaEngineClassFactory> factory;
    hr = CoCreateInstance(
        CLSID_MFMediaEngineClassFactory,
        nullptr,
        CLSCTX_INPROC_SERVER,
        IID_PPV_ARGS(&factory)
    );
    if (FAILED(hr))
    {
        Shutdown();
        m_hasError = true;
        return false;
    }

    // 4. تهيئة خصائص Media Foundation في وضع Frame-Server:
    // - عدم تمرير PLAYBACK_HWND يعني أن المحرك سيسلّم الإطارات عبر TransferVideoFrame.
    // - تحديد صيغة الخرج DXGI_FORMAT_B8G8R8A8_UNORM لتتوافق مباشرة مع Direct2D وWIC.
    m_callback.Attach(new MediaEngineCallback(this));

    Microsoft::WRL::ComPtr<IMFAttributes> attributes;
    hr = MFCreateAttributes(&attributes, 3);
    if (FAILED(hr))
    {
        Shutdown();
        m_hasError = true;
        return false;
    }

    attributes->SetUnknown(MF_MEDIA_ENGINE_CALLBACK, m_callback.Get());
    attributes->SetUINT32(MF_MEDIA_ENGINE_VIDEO_OUTPUT_FORMAT, DXGI_FORMAT_B8G8R8A8_UNORM);

    hr = factory->CreateInstance(0, attributes.Get(), &m_mediaEngine);
    if (FAILED(hr) || !m_mediaEngine)
    {
        Shutdown();
        m_hasError = true;
        return false;
    }

    // 5. ضبط التكرار التلقائي (Loop) وكتم الصوت الافتراضي والتشغيل التلقائي
    m_mediaEngine->SetLoop(TRUE);
    m_mediaEngine->SetMuted(muted ? TRUE : FALSE);
    m_mediaEngine->SetAutoPlay(TRUE);

    // 6. تمرير مسار الفيديو بصيغة BSTR إلى المحرك
    BSTR sourceBstr = SysAllocString(videoPath.c_str());
    if (!sourceBstr)
    {
        Shutdown();
        m_hasError = true;
        return false;
    }

    hr = m_mediaEngine->SetSource(sourceBstr);
    SysFreeString(sourceBstr);

    if (FAILED(hr))
    {
        Shutdown();
        m_hasError = true;
        return false;
    }

    return true;
}

void VideoEngine::Shutdown()
{
    if (m_callback)
    {
        m_callback->DetachOwner();
    }

    // الجزء الحساس: يجب استدعاء IMFMediaEngine::Shutdown قبل تحرير المؤشر لتجنب تسرب مراجع COM
    if (m_mediaEngine)
    {
        m_mediaEngine->Shutdown();
        m_mediaEngine.Reset();
    }

    m_callback.Reset();
    m_wicBitmap.Reset();
    m_wicFactory.Reset();
    m_wicWidth = 0;
    m_wicHeight = 0;

    {
        std::lock_guard<std::mutex> guard(m_frameMutex);
        m_framePixels.clear();
        m_videoWidth = 0;
        m_videoHeight = 0;
        m_frameStride = 0;
        m_frameId = 0;
    }

    m_isReady = false;

    if (m_mfStarted)
    {
        MFShutdown();
        m_mfStarted = false;
    }
}

void VideoEngine::OnMediaEvent(DWORD event, DWORD_PTR param1, DWORD param2)
{
    UNREFERENCED_PARAMETER(param1);
    UNREFERENCED_PARAMETER(param2);

    switch (event)
    {
    case MF_MEDIA_ENGINE_EVENT_LOADEDMETADATA:
        break;

    case MF_MEDIA_ENGINE_EVENT_CANPLAY:
        m_isReady = true;
        if (m_mediaEngine && !m_isPaused.load())
        {
            m_mediaEngine->Play();
        }
        break;

    case MF_MEDIA_ENGINE_EVENT_ENDED:
        // إجراء احتياطي لضمان التكرار حتى لو لم يكرر برنامج الترميز تلقائياً
        if (m_mediaEngine && !m_isPaused.load())
        {
            m_mediaEngine->SetCurrentTime(0.0);
            m_mediaEngine->Play();
        }
        break;

    case MF_MEDIA_ENGINE_EVENT_ERROR:
        m_hasError = true;
        break;

    default:
        break;
    }
}

bool VideoEngine::EnsureWicBitmap(uint32_t width, uint32_t height)
{
    if (m_wicBitmap && m_wicWidth == width && m_wicHeight == height)
    {
        return true;
    }

    if (!m_wicFactory)
    {
        return false;
    }

    m_wicBitmap.Reset();
    HRESULT hr = m_wicFactory->CreateBitmap(
        width,
        height,
        GUID_WICPixelFormat32bppBGRA,
        WICBitmapCacheOnLoad,
        &m_wicBitmap
    );
    if (FAILED(hr))
    {
        m_wicWidth = 0;
        m_wicHeight = 0;
        return false;
    }

    m_wicWidth = width;
    m_wicHeight = height;
    return true;
}

bool VideoEngine::TickFrame()
{
    if (!m_mediaEngine || m_hasError.load() || m_isPaused.load())
    {
        return false;
    }

    // التحقق من وجود إطار جديد جاهز للعرض في هذه اللحظة الزمنية
    LONGLONG pts = 0;
    if (m_mediaEngine->OnVideoStreamTick(&pts) != S_OK)
    {
        return false;
    }

    DWORD vw = 0;
    DWORD vh = 0;
    if (FAILED(m_mediaEngine->GetNativeVideoSize(&vw, &vh)) || vw == 0 || vh == 0)
    {
        return false;
    }

    if (!EnsureWicBitmap(vw, vh))
    {
        return false;
    }

    MFVideoNormalizedRect srcNorm = { 0.0f, 0.0f, 1.0f, 1.0f };
    RECT dstRect = { 0, 0, static_cast<LONG>(vw), static_cast<LONG>(vh) };
    MFARGB borderColor = { 0, 0, 0, 255 };

    // نقل الإطار من خط أنابيب Media Foundation إلى IWICBitmap
    HRESULT hr = m_mediaEngine->TransferVideoFrame(
        m_wicBitmap.Get(),
        &srcNorm,
        &dstRect,
        &borderColor
    );
    if (FAILED(hr))
    {
        return false;
    }

    WICRect lockRect = { 0, 0, static_cast<INT>(vw), static_cast<INT>(vh) };
    Microsoft::WRL::ComPtr<IWICBitmapLock> lock;
    if (SUCCEEDED(m_wicBitmap->Lock(&lockRect, WICBitmapLockRead, &lock)))
    {
        UINT bufferSize = 0;
        UINT stride = 0;
        BYTE* data = nullptr;
        if (SUCCEEDED(lock->GetStride(&stride)) &&
            SUCCEEDED(lock->GetDataPointer(&bufferSize, &data)) &&
            data && bufferSize > 0)
        {
            std::lock_guard<std::mutex> guard(m_frameMutex);
            m_videoWidth = vw;
            m_videoHeight = vh;
            m_frameStride = stride;
            m_framePixels.assign(data, data + bufferSize);
            ++m_frameId;
            return true;
        }
    }

    return false;
}

bool VideoEngine::ConsumeLatestFrame(
    uint64_t& inOutFrameId,
    uint32_t& outWidth,
    uint32_t& outHeight,
    const std::function<void(const uint8_t* pixels, uint32_t width, uint32_t height, uint32_t stride)>& uploadFn) const
{
    std::lock_guard<std::mutex> guard(m_frameMutex);
    if (m_frameId == 0 || m_framePixels.empty())
    {
        return false;
    }

    outWidth = m_videoWidth;
    outHeight = m_videoHeight;

    if (inOutFrameId != m_frameId)
    {
        uploadFn(m_framePixels.data(), m_videoWidth, m_videoHeight, m_frameStride);
        inOutFrameId = m_frameId;
    }

    return true;
}

void VideoEngine::SetPaused(bool paused)
{
    bool previous = m_isPaused.exchange(paused);
    if (previous == paused || !m_mediaEngine)
    {
        return;
    }

    if (paused)
    {
        m_mediaEngine->Pause();
    }
    else if (m_isReady.load())
    {
        m_mediaEngine->Play();
    }
}

void VideoEngine::SetMuted(bool muted)
{
    m_isMuted = muted;
    if (m_mediaEngine)
    {
        m_mediaEngine->SetMuted(muted ? TRUE : FALSE);
    }
}
