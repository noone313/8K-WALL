#pragma once

#include <string>
#include <vector>

// أوضاع عرض الخلفية على الشاشات المتعددة
enum class DisplayMode
{
    Span,       // فيديو واحد يمتد عبر جميع الشاشات
    Clone,      // نفس المحتوى مكرر على كل شاشة (موارد مشتركة)
    PerMonitor  // محتوى مستقل لكل شاشة
};

// بنية إعدادات التطبيق المحفوظة في settings.json بجانب الملف التنفيذي
struct AppSettings
{
    std::wstring videoPath;                  // مسار ملف الفيديو (MP4 / WMV)
    std::wstring webPackagePath;             // Local Web package directory containing index.html.
    std::vector<std::wstring> perMonitorVideos; // مسارات اختيارية لكل شاشة في وضع PerMonitor
    DisplayMode displayMode = DisplayMode::Clone;
    bool useVideoMode = false;               // التبديل بين نمط الدائرة (false) ونمط الفيديو (true)
    bool useWebMode = false;
    bool pauseOnFullscreen = true;           // إيقاف الرسم تلقائياً عند وجود تطبيق بملء الشاشة
    bool pauseOnBattery = false;             // إيقاف الرسم عند التشغيل على البطارية
    bool muted = true;                       // كتم صوت الفيديو (افتراضي)
};

// إدارة تحميل وحفظ الإعدادات بصيغة JSON باستخدام nlohmann/json
class SettingsManager
{
public:
    SettingsManager() = default;

    // تحديد مسار settings.json بجانب ملف الـ exe
    static std::wstring GetSettingsFilePath();

    // تحميل الإعدادات (وإنشاء ملف افتراضي إذا لم يكن موجوداً)
    bool Load(AppSettings& outSettings) const;

    // حفظ الإعدادات الحالية إلى settings.json
    bool Save(const AppSettings& settings) const;

    // دوال مساعدة لتحويل النصوص وأنماط العرض
    static std::string DisplayModeToString(DisplayMode mode);
    static DisplayMode StringToDisplayMode(const std::string& str);
    static std::string WideToUtf8(const std::wstring& wide);
    static std::wstring Utf8ToWide(const std::string& utf8);
};
