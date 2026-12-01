#pragma once

#include "WallpaperSource.h"

#include <windows.h>
#include <mfapi.h>
#include <mfmediaengine.h>
#include <wincodec.h>
#include <wrl/client.h>

#include <atomic>
#include <cstdint>
#include <functional>
#include <mutex>
#include <string>

class VideoEngine;

// فئة استقبال أحداث Media Foundation (تُستدعى من خيوط المعالجة الخلفية لـ MF)
class MediaEngineCallback final : public IMFMediaEngineNotify
{
public:
    explicit MediaEngineCallback(VideoEngine* owner) : m_owner(owner) {}

    STDMETHODIMP QueryInterface(REFIID riid, void** ppv) override;
    STDMETHODIMP_(ULONG) AddRef() override;
    STDMETHODIMP_(ULONG) Release() override;
    STDMETHODIMP EventNotify(DWORD event, DWORD_PTR param1, DWORD param2) override;

    void DetachOwner();

private:
    ~MediaEngineCallback() = default;

    LONG m_refCount = 1;
    std::recursive_mutex m_ownerMutex;
    VideoEngine* m_owner = nullptr;
};

// محرك تشغيل الفيديو (MP4 / WMV) باستخدام Media Foundation (IMFMediaEngine)
// يعمل في وضع Frame-Server لتزويد نوافذ Direct2D بإطارات جاهزة (مع دعم المشاركة في وضع Clone وSpan)
class VideoEngine
{
public:
    VideoEngine() = default;
    ~VideoEngine();

    VideoEngine(const VideoEngine&) = delete;
    VideoEngine& operator=(const VideoEngine&) = delete;

    bool Initialize(const WallpaperDefinition& wallpaper, bool muted, uint32_t outputWidth, uint32_t outputHeight);
    // تحميل ملف الفيديو وتجهيز محرك Media Foundation بأبعاد إطار الإخراج المطلوبة
    bool Initialize(const std::wstring& videoPath, bool muted, uint32_t outputWidth, uint32_t outputHeight);
    void Shutdown();

    // التحقق من وجود إطار جديد ونقله إلى المخزن المشترك (يُستدعى مرة واحدة لكل دورة رسم)
    bool TickFrame();

    // تقديم أحدث إطار WIC مباشرة إلى هدف Direct2D (يتخطى النقل إذا لم يتغير رقم الإطار)
    bool ConsumeLatestFrame(
        uint64_t& inOutFrameId,
        uint32_t& outWidth,
        uint32_t& outHeight,
        const std::function<void(IWICBitmap* bitmap, uint32_t width, uint32_t height)>& uploadFn
    ) const;

    // التحكم في التشغيل والصوت (عند قفل الشاشة / ملء الشاشة / قائمة الـ Tray)
    void SetPaused(bool paused);
    void SetMuted(bool muted);
    bool SetSource(const std::wstring& videoPath);
    uint64_t GetFrameId() const;

    bool IsPaused() const { return m_isPaused.load(); }
    bool IsMuted() const { return m_isMuted.load(); }
    bool HasError() const { return m_hasError.load(); }
    bool IsReady() const { return m_isReady.load(); }
    const std::wstring& GetVideoPath() const { return m_videoPath; }

    // معالج أحداث IMFMediaEngineNotify
    void OnMediaEvent(DWORD event, DWORD_PTR param1, DWORD param2);

private:
    bool EnsureWicBitmap(uint32_t width, uint32_t height);

private:
    std::wstring m_videoPath;
    bool m_mfStarted = false;

    Microsoft::WRL::ComPtr<IMFMediaEngine> m_mediaEngine;
    Microsoft::WRL::ComPtr<MediaEngineCallback> m_callback;
    Microsoft::WRL::ComPtr<IWICImagingFactory> m_wicFactory;
    Microsoft::WRL::ComPtr<IWICBitmap> m_wicBitmap;
    uint32_t m_wicWidth = 0;
    uint32_t m_wicHeight = 0;
    uint32_t m_outputWidth = 0;
    uint32_t m_outputHeight = 0;

    mutable std::mutex m_frameMutex;
    uint32_t m_videoWidth = 0;
    uint32_t m_videoHeight = 0;
    uint64_t m_frameId = 0;

    std::atomic<bool> m_isReady{ false };
    std::atomic<bool> m_hasError{ false };
    std::atomic<bool> m_isPaused{ false };
    std::atomic<bool> m_isMuted{ true };
    bool m_pixelFormatLogged = false;
};
