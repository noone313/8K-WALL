#include "Settings.h"

#include <windows.h>
#include <nlohmann/json.hpp>

#include <fstream>
#include <filesystem>

using json = nlohmann::json;

std::wstring SettingsManager::GetSettingsFilePath()
{
    wchar_t exePath[MAX_PATH] = {};
    DWORD len = GetModuleFileNameW(nullptr, exePath, MAX_PATH);
    if (len == 0 || len >= MAX_PATH)
    {
        return L"settings.json";
    }

    std::wstring path(exePath, len);
    size_t lastSlash = path.find_last_of(L"\\/");
    if (lastSlash != std::wstring::npos)
    {
        path.resize(lastSlash + 1);
    }
    path += L"settings.json";
    return path;
}

std::string SettingsManager::WideToUtf8(const std::wstring& wide)
{
    if (wide.empty())
    {
        return {};
    }

    int sizeNeeded = WideCharToMultiByte(
        CP_UTF8, 0, wide.c_str(), static_cast<int>(wide.size()), nullptr, 0, nullptr, nullptr
    );
    if (sizeNeeded <= 0)
    {
        return {};
    }

    std::string utf8(static_cast<size_t>(sizeNeeded), '\0');
    WideCharToMultiByte(
        CP_UTF8, 0, wide.c_str(), static_cast<int>(wide.size()), &utf8[0], sizeNeeded, nullptr, nullptr
    );
    return utf8;
}

std::wstring SettingsManager::Utf8ToWide(const std::string& utf8)
{
    if (utf8.empty())
    {
        return {};
    }

    int sizeNeeded = MultiByteToWideChar(
        CP_UTF8, 0, utf8.c_str(), static_cast<int>(utf8.size()), nullptr, 0
    );
    if (sizeNeeded <= 0)
    {
        return {};
    }

    std::wstring wide(static_cast<size_t>(sizeNeeded), L'\0');
    MultiByteToWideChar(
        CP_UTF8, 0, utf8.c_str(), static_cast<int>(utf8.size()), &wide[0], sizeNeeded
    );
    return wide;
}

std::string SettingsManager::DisplayModeToString(DisplayMode mode)
{
    switch (mode)
    {
    case DisplayMode::Span:       return "Span";
    case DisplayMode::Clone:      return "Clone";
    case DisplayMode::PerMonitor: return "PerMonitor";
    default:                      return "Clone";
    }
}

DisplayMode SettingsManager::StringToDisplayMode(const std::string& str)
{
    if (str == "Span")       return DisplayMode::Span;
    if (str == "PerMonitor") return DisplayMode::PerMonitor;
    return DisplayMode::Clone;
}

bool SettingsManager::Load(AppSettings& outSettings) const
{
    // قيم افتراضية آمنة
    outSettings = AppSettings{};

    std::wstring filePath = GetSettingsFilePath();
    std::ifstream file(std::filesystem::path(filePath), std::ios::binary);
    if (!file.is_open())
    {
        // إنشاء ملف إعدادات افتراضي بجانب الـ exe عند التشغيل الأول
        Save(outSettings);
        return false;
    }

    try
    {
        json data = json::parse(file);

        if (data.contains("videoPath") && data["videoPath"].is_string())
        {
            outSettings.videoPath = Utf8ToWide(data["videoPath"].get<std::string>());
        }

        if (data.contains("webPackagePath") && data["webPackagePath"].is_string())
        {
            outSettings.webPackagePath = Utf8ToWide(data["webPackagePath"].get<std::string>());
        }

        if (data.contains("perMonitorVideos") && data["perMonitorVideos"].is_array())
        {
            for (const auto& item : data["perMonitorVideos"])
            {
                if (item.is_string())
                {
                    outSettings.perMonitorVideos.push_back(Utf8ToWide(item.get<std::string>()));
                }
            }
        }

        if (data.contains("displayMode") && data["displayMode"].is_string())
        {
            outSettings.displayMode = StringToDisplayMode(data["displayMode"].get<std::string>());
        }

        if (data.contains("useVideoMode") && data["useVideoMode"].is_boolean())
        {
            outSettings.useVideoMode = data["useVideoMode"].get<bool>();
        }
        else
        {
            // تفعيل نمط الفيديو تلقائياً إذا زوّد المستخدم مسار فيديو في JSON ولم يحدد useVideoMode
            outSettings.useVideoMode = !outSettings.videoPath.empty();
        }

        if (data.contains("useWebMode") && data["useWebMode"].is_boolean())
        {
            outSettings.useWebMode = data["useWebMode"].get<bool>();
        }
        if (outSettings.useWebMode)
        {
            outSettings.useVideoMode = false;
        }

        if (data.contains("pauseOnFullscreen") && data["pauseOnFullscreen"].is_boolean())
        {
            outSettings.pauseOnFullscreen = data["pauseOnFullscreen"].get<bool>();
        }

        if (data.contains("pauseOnBattery") && data["pauseOnBattery"].is_boolean())
        {
            outSettings.pauseOnBattery = data["pauseOnBattery"].get<bool>();
        }

        if (data.contains("muted") && data["muted"].is_boolean())
        {
            outSettings.muted = data["muted"].get<bool>();
        }

        return true;
    }
    catch (...)
    {
        // في حال تلف ملف JSON نحتفظ بالإعدادات الافتراضية دون تعطل التطبيق
        outSettings = AppSettings{};
        return false;
    }
}

bool SettingsManager::Save(const AppSettings& settings) const
{
    json data;
    data["videoPath"] = WideToUtf8(settings.videoPath);
    data["webPackagePath"] = WideToUtf8(settings.webPackagePath);
    data["displayMode"] = DisplayModeToString(settings.displayMode);
    data["useVideoMode"] = settings.useVideoMode;
    data["useWebMode"] = settings.useWebMode;
    data["pauseOnFullscreen"] = settings.pauseOnFullscreen;
    data["pauseOnBattery"] = settings.pauseOnBattery;
    data["muted"] = settings.muted;

    json perMonitorArr = json::array();
    if (settings.displayMode == DisplayMode::PerMonitor)
    {
        for (const auto& path : settings.perMonitorVideos)
        {
            perMonitorArr.push_back(WideToUtf8(path));
        }
    }
    data["perMonitorVideos"] = perMonitorArr;

    std::wstring filePath = GetSettingsFilePath();
    std::ofstream file(std::filesystem::path(filePath), std::ios::binary | std::ios::trunc);
    if (!file.is_open())
    {
        return false;
    }

    file << data.dump(4);
    return file.good();
}
