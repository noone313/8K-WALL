#pragma once

#include "Settings.h"

#include <windows.h>
#include <commctrl.h>

#include <functional>
#include <string>
#include <vector>

struct SettingsMonitorInfo
{
	std::wstring deviceName;
	int width = 0;
	int height = 0;
	bool isPrimary = false;
};

class SettingsWindow
{
public:
	using ApplyCallback = std::function<bool(const AppSettings&, bool, std::wstring&)>;
	using TogglePauseCallback = std::function<bool()>;

	SettingsWindow(
		HINSTANCE instance,
		HWND owner,
		const AppSettings& initialSettings,
		const std::vector<SettingsMonitorInfo>& monitors,
		ApplyCallback apply,
		TogglePauseCallback togglePause
	);

	bool Show();
	HWND GetHwnd() const { return m_hwnd; }

private:
	enum ControlId : int
	{
		IDC_VIDEO_PATH = 1001,
		IDC_BROWSE_VIDEO,
		IDC_PREVIEW_VIDEO,
		IDC_WEB_PATH,
		IDC_BROWSE_WEB,
		IDC_STARTUP,
		IDC_MUTED,
		IDC_PAUSE_FULLSCREEN,
		IDC_PAUSE_BATTERY,
		IDC_VIDEO_MODE,
		IDC_WEB_MODE,
		IDC_DISPLAY_MODE,
		IDC_MONITOR_LIST,
		IDC_MONITOR_VIDEO,
		IDC_TOGGLE_PAUSE,
		IDC_MEMORY,
		IDC_RESET,
		IDC_SAVE,
		IDC_CANCEL,
		IDC_MODE_BALL,
		IDC_NAV_WALLPAPER,
		IDC_NAV_DISPLAY,
		IDC_NAV_PERFORMANCE,
		IDC_NAV_GENERAL,
		IDC_PAGE_TITLE,
		IDC_PAGE_DESCRIPTION,
		IDC_EMPTY_GUIDANCE,
		IDC_DISPLAY_DESCRIPTION,
		IDC_STATUS,
		IDC_PROJECT_LINK,
		IDC_APPLY
	};

	enum class Page
	{
		Wallpaper,
		Display,
		Performance,
		General
	};

	bool CreateControls();
	void PopulateControls(const AppSettings& settings);
	bool ReadControls(AppSettings& settings);
	void ShowPage(Page page);
	void UpdateWallpaperFields();
	void UpdateDisplayDescription();
	void UpdateMonitorRows();
	void BrowseVideoPath();
	void BrowseWebPackage();
	void ChooseMonitorVideo();
	void PreviewVideo();
	void SaveAndClose();
	void CancelAndClose();
	void UpdateMemoryLabel();
	void UpdatePauseButton();
	void ApplyWindowTheme();
	void RefreshFont();
	void LayoutControls();
	void ShowError(const std::wstring& message) const;

	static LRESULT CALLBACK WindowProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam);
	LRESULT HandleMessage(UINT message, WPARAM wParam, LPARAM lParam);

	HINSTANCE m_instance = nullptr;
	HWND m_owner = nullptr;
	HWND m_hwnd = nullptr;
	HWND m_videoPath = nullptr;
	HWND m_webPath = nullptr;
	HWND m_displayMode = nullptr;
	HWND m_monitorList = nullptr;
	HWND m_memoryLabel = nullptr;
	HWND m_pauseButton = nullptr;
	HWND m_statusLabel = nullptr;
	HFONT m_font = nullptr;
	UINT m_dpi = 96;

	AppSettings m_initialSettings;
	AppSettings m_pendingSettings;
	std::vector<SettingsMonitorInfo> m_monitors;
	std::vector<std::wstring> m_monitorPaths;
	ApplyCallback m_apply;
	TogglePauseCallback m_togglePause;
	bool m_initialStartupEnabled = false;
	bool m_previewed = false;
	Page m_activePage = Page::Wallpaper;
};
