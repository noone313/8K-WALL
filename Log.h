#pragma once

#include <windows.h>

#include <cstdarg>
#include <cstdio>
#include <mutex>
#include <string>

// سجل تشخيصي بسيط للتطبيق (ملف LiveWallpaperMVP.log بجانب الملف التنفيذي،
// مع بديل في مجلد Temp إذا كان مجلد التطبيق غير قابل للكتابة).
// يُستخدم لالتقاط سبب أي فشل صامت بدلاً من إنهاء العملية بدون أي أثر.
inline const std::wstring& LwLogFilePath()
{
    static const std::wstring path = []() -> std::wstring
    {
        wchar_t exePath[MAX_PATH] = {};
        GetModuleFileNameW(nullptr, exePath, MAX_PATH);

        std::wstring dir(exePath);
        const size_t slash = dir.find_last_of(L'\\');
        if (slash != std::wstring::npos)
        {
            dir.resize(slash);
        }

        std::wstring candidate = dir + L"\\LiveWallpaperMVP.log";
        FILE* probe = nullptr;
        if (_wfopen_s(&probe, candidate.c_str(), L"a") == 0 && probe != nullptr)
        {
            fclose(probe);
            return candidate;
        }

        wchar_t tempPath[MAX_PATH] = {};
        GetTempPathW(MAX_PATH, tempPath);
        return std::wstring(tempPath) + L"LiveWallpaperMVP.log";
    }();
    return path;
}

inline std::mutex& LwLogMutex()
{
    static std::mutex mutex;
    return mutex;
}

inline FILE*& LwLogFile()
{
    static FILE* logFile = nullptr;
    return logFile;
}

inline unsigned& LwLogFlushCount()
{
    static unsigned count = 0;
    return count;
}

inline void LwLogClose();

// في كل تشغيل نبدأ بملف جديد بترميز UTF-8 لتفادي تضخم السجل
inline void LwLogReset()
{
    std::lock_guard<std::mutex> lock(LwLogMutex());
    FILE*& logFile = LwLogFile();
    if (logFile)
    {
        fflush(logFile);
        fclose(logFile);
        logFile = nullptr;
    }
    if (_wfopen_s(&logFile, LwLogFilePath().c_str(), L"wb") == 0 && logFile != nullptr)
    {
        constexpr unsigned char utf8Bom[] = { 0xEF, 0xBB, 0xBF };
        fwrite(utf8Bom, 1, sizeof(utf8Bom), logFile);
        fflush(logFile);
        LwLogFlushCount() = 0;
    }
}

inline void LwLog(const wchar_t* fmt, ...)
{
    wchar_t message[2048] = {};
    va_list args;
    va_start(args, fmt);
    _vsnwprintf_s(message, _countof(message), _TRUNCATE, fmt, args);
    va_end(args);

    SYSTEMTIME st = {};
    GetLocalTime(&st);

    wchar_t line[2304] = {};
    _snwprintf_s(
        line,
        _countof(line),
        _TRUNCATE,
        L"[%02d:%02d:%02d.%03d] %s\n",
        st.wHour,
        st.wMinute,
        st.wSecond,
        st.wMilliseconds,
        message
    );

    OutputDebugStringW(line);

    const int byteCount = WideCharToMultiByte(CP_UTF8, 0, line, -1, nullptr, 0, nullptr, nullptr);
    if (byteCount <= 1)
    {
        return;
    }

    std::string utf8(static_cast<size_t>(byteCount), '\0');
    if (WideCharToMultiByte(CP_UTF8, 0, line, -1, utf8.data(), byteCount, nullptr, nullptr) == 0)
    {
        return;
    }

    std::lock_guard<std::mutex> lock(LwLogMutex());
    FILE*& logFile = LwLogFile();
    if (logFile)
    {
        fwrite(utf8.data(), 1, static_cast<size_t>(byteCount - 1), logFile);
        if (++LwLogFlushCount() >= 10)
        {
            fflush(logFile);
            LwLogFlushCount() = 0;
        }
    }
}

inline void LwLogClose()
{
    std::lock_guard<std::mutex> lock(LwLogMutex());
    FILE*& logFile = LwLogFile();
    if (logFile)
    {
        fflush(logFile);
        fclose(logFile);
        logFile = nullptr;
    }
}
