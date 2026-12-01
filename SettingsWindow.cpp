#include "SettingsWindow.h"

#include "StartupManager.h"
#include "resource.h"

#include <commdlg.h>
#include <dwmapi.h>
#include <psapi.h>
#include <shellapi.h>
#include <shlobj.h>

#include <algorithm>

namespace
{
	constexpr wchar_t WINDOW_CLASS[] = L"LiveWallpaperSettingsWindowClass";
	constexpr UINT_PTR MEMORY_TIMER_ID = 1;
	constexpr wchar_t PERSONALIZE_KEY[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize";
	constexpr wchar_t APPS_USE_LIGHT_THEME_VALUE[] = L"AppsUseLightTheme";

	int ScaleForDpi(int value, UINT dpi)
	{
		return MulDiv(value, static_cast<int>(dpi ? dpi : 96), 96);
	}

	BOOL CALLBACK MatchFontFace(const LOGFONTW* font, const TEXTMETRICW*, DWORD, LPARAM parameter)
	{
		auto* requestedFace = reinterpret_cast<const wchar_t*>(parameter);
		return _wcsicmp(font->lfFaceName, requestedFace) == 0 ? 1 : 0;
	}

	bool FontFaceExists(HWND hwnd, const wchar_t* faceName)
	{
		HDC dc = GetDC(hwnd);
		if (!dc)
		{
			return false;
		}

		LOGFONTW requested = {};
		requested.lfCharSet = DEFAULT_CHARSET;
		wcscpy_s(requested.lfFaceName, faceName);
		const bool found = EnumFontFamiliesExW(
			dc,
			&requested,
			MatchFontFace,
			reinterpret_cast<LPARAM>(faceName),
			0
		) != 0;
		ReleaseDC(hwnd, dc);
		return found;
	}

	HFONT CreateSettingsFont(HWND hwnd, UINT dpi)
	{
		NONCLIENTMETRICSW metrics = {};
		metrics.cbSize = sizeof(metrics);
		if (!SystemParametersInfoForDpi(SPI_GETNONCLIENTMETRICS, sizeof(metrics), &metrics, 0, dpi))
		{
			if (!SystemParametersInfoW(SPI_GETNONCLIENTMETRICS, sizeof(metrics), &metrics, 0))
			{
				return nullptr;
			}
		}

		LOGFONTW font = metrics.lfMessageFont;
		const wchar_t* preferredFace = FontFaceExists(hwnd, L"Segoe UI Variable")
			? L"Segoe UI Variable"
			: L"Segoe UI";
		wcscpy_s(font.lfFaceName, preferredFace);
		return CreateFontIndirectW(&font);
	}

	bool IsDarkModePreferred()
	{
		DWORD useLightTheme = 1;
		DWORD size = sizeof(useLightTheme);
		return RegGetValueW(
			HKEY_CURRENT_USER,
			PERSONALIZE_KEY,
			APPS_USE_LIGHT_THEME_VALUE,
			RRF_RT_REG_DWORD,
			nullptr,
			&useLightTheme,
			&size
		) == ERROR_SUCCESS && useLightTheme == 0;
	}

	HWND AddControl(HWND parent, const wchar_t* type, const wchar_t* text, DWORD style, int x, int y, int width, int height, int id)
	{
		const UINT dpi = GetDpiForWindow(parent);
		return CreateWindowExW(
			0,
			type,
			text,
			WS_CHILD | WS_VISIBLE | style,
			ScaleForDpi(x, dpi),
			ScaleForDpi(y, dpi),
			ScaleForDpi(width, dpi),
			ScaleForDpi(height, dpi),
			parent,
			reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)),
			reinterpret_cast<HINSTANCE>(GetWindowLongPtrW(parent, GWLP_HINSTANCE)),
			nullptr
		);
	}
}

SettingsWindow::SettingsWindow(
	HINSTANCE instance,
	HWND owner,
	const AppSettings& initialSettings,
	const std::vector<SettingsMonitorInfo>& monitors,
	ApplyCallback apply,
	TogglePauseCallback togglePause)
	: m_instance(instance),
	  m_owner(owner),
	  m_initialSettings(initialSettings),
	  m_monitors(monitors),
	  m_apply(std::move(apply)),
	  m_togglePause(std::move(togglePause))
{
	m_monitorPaths = initialSettings.perMonitorVideos;
}

bool SettingsWindow::Show()
{
	if (m_hwnd && IsWindow(m_hwnd))
	{
		ShowWindow(m_hwnd, SW_SHOWNORMAL);
		SetForegroundWindow(m_hwnd);
		return true;
	}

	INITCOMMONCONTROLSEX controls = {};
	controls.dwSize = sizeof(controls);
	controls.dwICC = ICC_LISTVIEW_CLASSES;
	if (!InitCommonControlsEx(&controls))
	{
		MessageBoxW(m_owner, L"Could not initialize the display list controls.", L"LiveWallpaperMVP", MB_OK | MB_ICONERROR);
		return false;
	}

	StartupManager startupManager;
	std::wstring startupError;
	if (!startupManager.GetEnabled(m_initialStartupEnabled, startupError))
	{
		MessageBoxW(m_owner, startupError.c_str(), L"Startup setting error", MB_OK | MB_ICONERROR);
		return false;
	}

	WNDCLASSEXW windowClass = {};
	windowClass.cbSize = sizeof(windowClass);
	windowClass.lpfnWndProc = WindowProc;
	windowClass.hInstance = m_instance;
	windowClass.hCursor = LoadCursorW(nullptr, IDC_ARROW);
	windowClass.hIcon = LoadIconW(m_instance, MAKEINTRESOURCEW(IDI_APP_ICON));
	windowClass.hIconSm = windowClass.hIcon;
	if (!windowClass.hIcon)
	{
		windowClass.hIcon = LoadIconW(nullptr, IDI_APPLICATION);
		windowClass.hIconSm = windowClass.hIcon;
	}
	windowClass.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_BTNFACE + 1);
	windowClass.lpszClassName = WINDOW_CLASS;
	if (!RegisterClassExW(&windowClass) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS)
	{
		return false;
	}

	wchar_t windowTitle[128] = {};
	if (LoadStringW(m_instance, IDS_SETTINGS_TITLE, windowTitle, static_cast<int>(_countof(windowTitle))) == 0)
	{
		wcscpy_s(windowTitle, L"LiveWallpaperMVP Settings");
	}

	m_hwnd = CreateWindowExW(
		WS_EX_DLGMODALFRAME,
		WINDOW_CLASS,
		windowTitle,
		WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN,
		CW_USEDEFAULT,
		CW_USEDEFAULT,
		ScaleForDpi(940, GetDpiForSystem()),
		ScaleForDpi(700, GetDpiForSystem()),
		nullptr,
		nullptr,
		m_instance,
		this
	);
	if (!m_hwnd)
	{
		return false;
	}

	ShowWindow(m_hwnd, SW_SHOWNORMAL);
	UpdateWindow(m_hwnd);
	SetForegroundWindow(m_hwnd);
	return true;
}

bool SettingsWindow::CreateControls()
{
	AddControl(m_hwnd, L"STATIC", L"LiveWallpaperMVP", SS_LEFT, 24, 24, 170, 28, 108);
	AddControl(m_hwnd, L"BUTTON", L"Wallpaper", BS_AUTORADIOBUTTON | BS_PUSHLIKE | BS_MULTILINE | WS_GROUP | WS_TABSTOP, 16, 84, 184, 48, IDC_NAV_WALLPAPER);
	AddControl(m_hwnd, L"BUTTON", L"Display", BS_AUTORADIOBUTTON | BS_PUSHLIKE | BS_MULTILINE | WS_TABSTOP, 16, 140, 184, 48, IDC_NAV_DISPLAY);
	AddControl(m_hwnd, L"BUTTON", L"Performance", BS_AUTORADIOBUTTON | BS_PUSHLIKE | BS_MULTILINE | WS_TABSTOP, 16, 196, 184, 48, IDC_NAV_PERFORMANCE);
	AddControl(m_hwnd, L"BUTTON", L"General", BS_AUTORADIOBUTTON | BS_PUSHLIKE | BS_MULTILINE | WS_TABSTOP, 16, 252, 184, 48, IDC_NAV_GENERAL);

	AddControl(m_hwnd, L"STATIC", L"Wallpaper", SS_LEFT, 224, 28, 500, 32, IDC_PAGE_TITLE);
	AddControl(m_hwnd, L"STATIC", L"Choose how your desktop looks.", SS_LEFT, 224, 64, 520, 24, IDC_PAGE_DESCRIPTION);

	AddControl(
		m_hwnd,
		L"BUTTON",
		L"Animated Ball\nLightweight built-in wallpaper",
		BS_AUTORADIOBUTTON | BS_PUSHLIKE | BS_MULTILINE | WS_GROUP | WS_TABSTOP,
		224,
		112,
		160,
		72,
		IDC_MODE_BALL
	);
	AddControl(
		m_hwnd,
		L"BUTTON",
		L"Video\nPlay a local video",
		BS_AUTORADIOBUTTON | BS_PUSHLIKE | BS_MULTILINE | WS_TABSTOP,
		396,
		112,
		160,
		72,
		IDC_VIDEO_MODE
	);
	AddControl(
		m_hwnd,
		L"BUTTON",
		L"Web page\nRender a local HTML package",
		BS_AUTORADIOBUTTON | BS_PUSHLIKE | BS_MULTILINE | WS_TABSTOP,
		568,
		112,
		160,
		72,
		IDC_WEB_MODE
	);
	AddControl(m_hwnd, L"STATIC", L"Choose a video or a web page to get started.", SS_LEFT, 224, 208, 520, 26, IDC_EMPTY_GUIDANCE);

	AddControl(m_hwnd, L"STATIC", L"Video file:", SS_LEFT, 224, 212, 100, 24, 101);
	m_videoPath = AddControl(m_hwnd, L"EDIT", L"", WS_BORDER | ES_AUTOHSCROLL | WS_TABSTOP, 224, 240, 430, 30, IDC_VIDEO_PATH);
	AddControl(m_hwnd, L"BUTTON", L"Browse...", BS_PUSHBUTTON | WS_TABSTOP, 664, 240, 92, 30, IDC_BROWSE_VIDEO);
	AddControl(m_hwnd, L"BUTTON", L"Preview", BS_PUSHBUTTON | WS_TABSTOP, 664, 280, 92, 30, IDC_PREVIEW_VIDEO);

	AddControl(m_hwnd, L"STATIC", L"Web package folder:", SS_LEFT, 224, 212, 180, 24, 104);
	m_webPath = AddControl(m_hwnd, L"EDIT", L"", WS_BORDER | ES_AUTOHSCROLL | WS_TABSTOP, 224, 240, 430, 30, IDC_WEB_PATH);
	AddControl(m_hwnd, L"BUTTON", L"Browse...", BS_PUSHBUTTON | WS_TABSTOP, 664, 240, 92, 30, IDC_BROWSE_WEB);

	AddControl(m_hwnd, L"STATIC", L"Display mode:", SS_LEFT, 224, 112, 120, 26, 102);
	m_displayMode = AddControl(m_hwnd, L"COMBOBOX", L"", CBS_DROPDOWNLIST | WS_VSCROLL | WS_TABSTOP, 224, 144, 200, 150, IDC_DISPLAY_MODE);
	SendMessageW(m_displayMode, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"Span"));
	SendMessageW(m_displayMode, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"Clone"));
	SendMessageW(m_displayMode, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"Per monitor"));
	AddControl(m_hwnd, L"STATIC", L"", SS_LEFT, 440, 144, 316, 44, IDC_DISPLAY_DESCRIPTION);

	m_monitorList = AddControl(
		m_hwnd,
		WC_LISTVIEWW,
		L"",
		LVS_REPORT | LVS_SINGLESEL | LVS_SHOWSELALWAYS | WS_BORDER | WS_TABSTOP,
		224,
		208,
		532,
		260,
		IDC_MONITOR_LIST
	);
	ListView_SetExtendedListViewStyle(m_monitorList, LVS_EX_FULLROWSELECT | LVS_EX_GRIDLINES);

	LVCOLUMNW column = {};
	column.mask = LVCF_TEXT | LVCF_WIDTH | LVCF_SUBITEM;
	column.pszText = const_cast<LPWSTR>(L"Display");
	column.cx = ScaleForDpi(180, m_dpi);
	ListView_InsertColumn(m_monitorList, 0, &column);
	column.pszText = const_cast<LPWSTR>(L"Resolution");
	column.cx = ScaleForDpi(120, m_dpi);
	ListView_InsertColumn(m_monitorList, 1, &column);
	column.pszText = const_cast<LPWSTR>(L"Video file");
	column.cx = ScaleForDpi(232, m_dpi);
	ListView_InsertColumn(m_monitorList, 2, &column);

	AddControl(m_hwnd, L"BUTTON", L"Choose video for selected display...", BS_PUSHBUTTON | WS_TABSTOP, 224, 484, 300, 32, IDC_MONITOR_VIDEO);

	AddControl(m_hwnd, L"BUTTON", L"Pause on fullscreen", BS_AUTOCHECKBOX | WS_TABSTOP, 224, 112, 360, 32, IDC_PAUSE_FULLSCREEN);
	AddControl(m_hwnd, L"BUTTON", L"Pause on battery", BS_AUTOCHECKBOX | WS_TABSTOP, 224, 156, 360, 32, IDC_PAUSE_BATTERY);
	AddControl(m_hwnd, L"BUTTON", L"Mute audio", BS_AUTOCHECKBOX | WS_TABSTOP, 224, 200, 360, 32, IDC_MUTED);
	m_pauseButton = AddControl(m_hwnd, L"BUTTON", L"Pause wallpaper", BS_PUSHBUTTON | WS_TABSTOP, 224, 260, 180, 32, IDC_TOGGLE_PAUSE);

	AddControl(m_hwnd, L"BUTTON", L"Run at Windows startup", BS_AUTOCHECKBOX | WS_TABSTOP, 224, 112, 360, 32, IDC_STARTUP);
	AddControl(m_hwnd, L"STATIC", L"About LiveWallpaperMVP", SS_LEFT, 224, 176, 360, 28, 109);
	wchar_t versionText[64] = {};
	if (LoadStringW(m_instance, IDS_APP_VERSION, versionText, static_cast<int>(_countof(versionText))) == 0)
	{
		wcscpy_s(versionText, L"Version 1.0");
	}
	AddControl(m_hwnd, L"STATIC", versionText, SS_LEFT, 224, 212, 180, 24, 103);
	AddControl(m_hwnd, L"BUTTON", L"Open project on GitHub", BS_PUSHBUTTON | WS_TABSTOP, 224, 252, 220, 32, IDC_PROJECT_LINK);
	AddControl(m_hwnd, L"BUTTON", L"Reset to defaults...", BS_PUSHBUTTON | WS_TABSTOP, 224, 312, 220, 32, IDC_RESET);

	m_memoryLabel = AddControl(m_hwnd, L"STATIC", L"Memory: -- MB", SS_LEFT, 224, 0, 180, 24, IDC_MEMORY);
	m_statusLabel = AddControl(m_hwnd, L"STATIC", L"Ready", SS_LEFT, 224, 0, 360, 24, IDC_STATUS);
	AddControl(m_hwnd, L"BUTTON", L"Apply", BS_PUSHBUTTON | WS_TABSTOP, 0, 0, 92, 34, IDC_APPLY);
	AddControl(m_hwnd, L"BUTTON", L"OK", BS_DEFPUSHBUTTON | WS_TABSTOP, 0, 0, 92, 34, IDC_SAVE);
	AddControl(m_hwnd, L"BUTTON", L"Cancel", BS_PUSHBUTTON | WS_TABSTOP, 0, 0, 92, 34, IDC_CANCEL);

	if (!m_videoPath || !m_webPath || !m_displayMode || !m_monitorList || !m_memoryLabel ||
		!m_pauseButton || !m_statusLabel)
	{
		return false;
	}

	RefreshFont();

	AppSettings initial = m_initialSettings;
	PopulateControls(initial);
	CheckDlgButton(m_hwnd, IDC_STARTUP, m_initialStartupEnabled ? BST_CHECKED : BST_UNCHECKED);
	UpdateMonitorRows();
	UpdatePauseButton();
	UpdateMemoryLabel();
	LayoutControls();
	ShowPage(Page::Wallpaper);
	SetTimer(m_hwnd, MEMORY_TIMER_ID, 1000, nullptr);
	return true;
}

void SettingsWindow::ApplyWindowTheme()
{
	HIGHCONTRASTW highContrast = {};
	highContrast.cbSize = sizeof(highContrast);
	const bool highContrastEnabled =
		SystemParametersInfoW(SPI_GETHIGHCONTRAST, sizeof(highContrast), &highContrast, 0) &&
		(highContrast.dwFlags & HCF_HIGHCONTRASTON) != 0;

	const BOOL darkMode = IsDarkModePreferred() && !highContrastEnabled;
	DwmSetWindowAttribute(m_hwnd, DWMWA_USE_IMMERSIVE_DARK_MODE, &darkMode, sizeof(darkMode));

	if (!highContrastEnabled)
	{
		const DWM_WINDOW_CORNER_PREFERENCE corners = DWMWCP_ROUND;
		DwmSetWindowAttribute(m_hwnd, DWMWA_WINDOW_CORNER_PREFERENCE, &corners, sizeof(corners));
		const DWORD backdrop = 2;
		DwmSetWindowAttribute(m_hwnd, DWMWA_SYSTEMBACKDROP_TYPE, &backdrop, sizeof(backdrop));
	}
}

void SettingsWindow::RefreshFont()
{
	HFONT font = CreateSettingsFont(m_hwnd, m_dpi);
	if (!font)
	{
		return;
	}

	HFONT previousFont = m_font;
	m_font = font;
	EnumChildWindows(
		m_hwnd,
		[](HWND control, LPARAM fontParameter) -> BOOL
		{
			SendMessageW(control, WM_SETFONT, static_cast<WPARAM>(fontParameter), TRUE);
			return TRUE;
		},
		reinterpret_cast<LPARAM>(m_font)
	);
	if (previousFont)
	{
		DeleteObject(previousFont);
	}
}

void SettingsWindow::LayoutControls()
{
	RECT client = {};
	GetClientRect(m_hwnd, &client);
	const int logicalWidth = MulDiv(client.right, 96, static_cast<int>(m_dpi));
	const int logicalHeight = MulDiv(client.bottom, 96, static_cast<int>(m_dpi));
	const int contentX = 224;
	const int contentWidth = (std::max)(360, logicalWidth - contentX - 24);
	const int footerY = (std::max)(560, logicalHeight - 60);
	const int cardGap = 12;
	const int cardWidth = (contentWidth - cardGap * 2) / 3;

	const auto move = [this](int id, int x, int y, int width, int height)
	{
		HWND control = GetDlgItem(m_hwnd, id);
		if (control)
		{
			SetWindowPos(
				control,
				nullptr,
				ScaleForDpi(x, m_dpi),
				ScaleForDpi(y, m_dpi),
				ScaleForDpi(width, m_dpi),
				ScaleForDpi(height, m_dpi),
				SWP_NOZORDER | SWP_NOACTIVATE
			);
		}
	};

	move(108, 24, 24, 170, 32);
	move(IDC_NAV_WALLPAPER, 16, 84, 184, 48);
	move(IDC_NAV_DISPLAY, 16, 140, 184, 48);
	move(IDC_NAV_PERFORMANCE, 16, 196, 184, 48);
	move(IDC_NAV_GENERAL, 16, 252, 184, 48);
	move(IDC_PAGE_TITLE, contentX, 28, contentWidth, 32);
	move(IDC_PAGE_DESCRIPTION, contentX, 64, contentWidth, 24);

	move(IDC_MODE_BALL, contentX, 112, cardWidth, 72);
	move(IDC_VIDEO_MODE, contentX + cardWidth + cardGap, 112, cardWidth, 72);
	move(IDC_WEB_MODE, contentX + (cardWidth + cardGap) * 2, 112, cardWidth, 72);
	move(IDC_EMPTY_GUIDANCE, contentX, 196, contentWidth, 26);
	move(101, contentX, 232, contentWidth, 24);
	move(IDC_VIDEO_PATH, contentX, 260, contentWidth - 112, 30);
	move(IDC_BROWSE_VIDEO, contentX + contentWidth - 100, 260, 100, 30);
	move(IDC_PREVIEW_VIDEO, contentX + contentWidth - 100, 300, 100, 30);
	move(104, contentX, 232, contentWidth, 24);
	move(IDC_WEB_PATH, contentX, 260, contentWidth - 112, 30);
	move(IDC_BROWSE_WEB, contentX + contentWidth - 100, 260, 100, 30);

	move(102, contentX, 112, 180, 24);
	move(IDC_DISPLAY_MODE, contentX, 144, 200, 150);
	move(IDC_DISPLAY_DESCRIPTION, contentX + 220, 144, contentWidth - 220, 44);
	const int displayListY = 208;
	const int displayListHeight = (std::max)(160, footerY - displayListY - 52);
	move(IDC_MONITOR_LIST, contentX, displayListY, contentWidth, displayListHeight);
	move(IDC_MONITOR_VIDEO, contentX, displayListY + displayListHeight + 12, 300, 32);

	move(IDC_PAUSE_FULLSCREEN, contentX, 112, contentWidth, 32);
	move(IDC_PAUSE_BATTERY, contentX, 156, contentWidth, 32);
	move(IDC_MUTED, contentX, 200, contentWidth, 32);
	move(IDC_TOGGLE_PAUSE, contentX, 260, 180, 32);

	move(IDC_STARTUP, contentX, 112, contentWidth, 32);
	move(109, contentX, 176, contentWidth, 28);
	move(103, contentX, 212, contentWidth, 24);
	move(IDC_PROJECT_LINK, contentX, 252, 240, 32);
	move(IDC_RESET, contentX, 312, 240, 32);

	move(IDC_STATUS, contentX, footerY, contentWidth - 300, 28);
	move(IDC_MEMORY, contentX + contentWidth - 290, footerY, 120, 28);
	move(IDC_APPLY, logicalWidth - 300, footerY - 4, 88, 36);
	move(IDC_SAVE, logicalWidth - 204, footerY - 4, 88, 36);
	move(IDC_CANCEL, logicalWidth - 108, footerY - 4, 88, 36);

	if (m_monitorList)
	{
		const int firstColumn = contentWidth * 34 / 100;
		const int secondColumn = contentWidth * 22 / 100;
		ListView_SetColumnWidth(m_monitorList, 0, ScaleForDpi(firstColumn, m_dpi));
		ListView_SetColumnWidth(m_monitorList, 1, ScaleForDpi(secondColumn, m_dpi));
		ListView_SetColumnWidth(m_monitorList, 2, ScaleForDpi(contentWidth - firstColumn - secondColumn, m_dpi));
	}
}

void SettingsWindow::ShowPage(Page page)
{
	m_activePage = page;
	SetWindowTextW(
		GetDlgItem(m_hwnd, IDC_PAGE_TITLE),
		page == Page::Wallpaper ? L"Wallpaper" :
		page == Page::Display ? L"Display" :
		page == Page::Performance ? L"Performance" : L"General"
	);
	SetWindowTextW(
		GetDlgItem(m_hwnd, IDC_PAGE_DESCRIPTION),
		page == Page::Wallpaper ? L"Choose how your desktop looks." :
		page == Page::Display ? L"Choose how wallpaper is arranged across displays." :
		page == Page::Performance ? L"Tune playback and pause behavior." :
		L"Startup and application information."
	);

	CheckDlgButton(m_hwnd, IDC_NAV_WALLPAPER, page == Page::Wallpaper ? BST_CHECKED : BST_UNCHECKED);
	CheckDlgButton(m_hwnd, IDC_NAV_DISPLAY, page == Page::Display ? BST_CHECKED : BST_UNCHECKED);
	CheckDlgButton(m_hwnd, IDC_NAV_PERFORMANCE, page == Page::Performance ? BST_CHECKED : BST_UNCHECKED);
	CheckDlgButton(m_hwnd, IDC_NAV_GENERAL, page == Page::General ? BST_CHECKED : BST_UNCHECKED);

	const auto show = [this](int id, bool visible)
	{
		HWND control = GetDlgItem(m_hwnd, id);
		if (control)
		{
			ShowWindow(control, visible ? SW_SHOW : SW_HIDE);
		}
	};
	const bool wallpaperPage = page == Page::Wallpaper;
	const bool displayPage = page == Page::Display;
	const bool performancePage = page == Page::Performance;
	const bool generalPage = page == Page::General;
	show(IDC_MODE_BALL, wallpaperPage);
	show(IDC_VIDEO_MODE, wallpaperPage);
	show(IDC_WEB_MODE, wallpaperPage);
	show(IDC_EMPTY_GUIDANCE, wallpaperPage);
	show(101, wallpaperPage);
	show(IDC_VIDEO_PATH, wallpaperPage);
	show(IDC_BROWSE_VIDEO, wallpaperPage);
	show(IDC_PREVIEW_VIDEO, wallpaperPage);
	show(104, wallpaperPage);
	show(IDC_WEB_PATH, wallpaperPage);
	show(IDC_BROWSE_WEB, wallpaperPage);
	show(102, displayPage);
	show(IDC_DISPLAY_MODE, displayPage);
	show(IDC_DISPLAY_DESCRIPTION, displayPage);
	show(IDC_MONITOR_LIST, displayPage);
	show(IDC_MONITOR_VIDEO, displayPage);
	show(IDC_PAUSE_FULLSCREEN, performancePage);
	show(IDC_PAUSE_BATTERY, performancePage);
	show(IDC_MUTED, performancePage);
	show(IDC_TOGGLE_PAUSE, performancePage);
	show(IDC_STARTUP, generalPage);
	show(109, generalPage);
	show(103, generalPage);
	show(IDC_PROJECT_LINK, generalPage);
	show(IDC_RESET, generalPage);
	UpdateWallpaperFields();
	UpdateDisplayDescription();
}

void SettingsWindow::UpdateWallpaperFields()
{
	const bool videoSelected = IsDlgButtonChecked(m_hwnd, IDC_VIDEO_MODE) == BST_CHECKED;
	const bool webSelected = IsDlgButtonChecked(m_hwnd, IDC_WEB_MODE) == BST_CHECKED;
	const bool wallpaperPage = m_activePage == Page::Wallpaper;
	const auto show = [this, wallpaperPage](int id, bool visible)
	{
		HWND control = GetDlgItem(m_hwnd, id);
		if (control)
		{
			ShowWindow(control, wallpaperPage && visible ? SW_SHOW : SW_HIDE);
		}
	};
	show(101, videoSelected);
	show(IDC_VIDEO_PATH, videoSelected);
	show(IDC_BROWSE_VIDEO, videoSelected);
	show(IDC_PREVIEW_VIDEO, videoSelected);
	show(104, webSelected);
	show(IDC_WEB_PATH, webSelected);
	show(IDC_BROWSE_WEB, webSelected);
	show(IDC_EMPTY_GUIDANCE, !videoSelected && !webSelected);
}

void SettingsWindow::UpdateDisplayDescription()
{
	const LRESULT selection = SendMessageW(m_displayMode, CB_GETCURSEL, 0, 0);
	const bool perMonitor = selection == 2;
	const wchar_t* description = selection == 0
		? L"Use one continuous wallpaper across connected displays."
		: selection == 2
			? L"Choose a separate video for each display."
			: L"Show the same wallpaper independently on every display.";
	SetWindowTextW(GetDlgItem(m_hwnd, IDC_DISPLAY_DESCRIPTION), description);
	const int visibility = m_activePage == Page::Display && perMonitor ? SW_SHOW : SW_HIDE;
	ShowWindow(m_monitorList, visibility);
	ShowWindow(GetDlgItem(m_hwnd, IDC_MONITOR_VIDEO), visibility);
}

void SettingsWindow::PopulateControls(const AppSettings& settings)
{
	m_pendingSettings = settings;
	SetWindowTextW(m_videoPath, settings.videoPath.c_str());
	SetWindowTextW(m_webPath, settings.webPackagePath.c_str());
	CheckDlgButton(m_hwnd, IDC_MUTED, settings.muted ? BST_CHECKED : BST_UNCHECKED);
	CheckDlgButton(m_hwnd, IDC_PAUSE_FULLSCREEN, settings.pauseOnFullscreen ? BST_CHECKED : BST_UNCHECKED);
	CheckDlgButton(m_hwnd, IDC_PAUSE_BATTERY, settings.pauseOnBattery ? BST_CHECKED : BST_UNCHECKED);
	CheckDlgButton(m_hwnd, IDC_VIDEO_MODE, settings.useVideoMode && !settings.useWebMode ? BST_CHECKED : BST_UNCHECKED);
	CheckDlgButton(m_hwnd, IDC_WEB_MODE, settings.useWebMode ? BST_CHECKED : BST_UNCHECKED);
	CheckDlgButton(
		m_hwnd,
		IDC_MODE_BALL,
		!settings.useVideoMode && !settings.useWebMode ? BST_CHECKED : BST_UNCHECKED
	);

	int selection = 1;
	if (settings.displayMode == DisplayMode::Span)
	{
		selection = 0;
	}
	else if (settings.displayMode == DisplayMode::PerMonitor)
	{
		selection = 2;
	}
	SendMessageW(m_displayMode, CB_SETCURSEL, selection, 0);
	UpdateWallpaperFields();
	UpdateDisplayDescription();
}

bool SettingsWindow::ReadControls(AppSettings& settings)
{
	const HWND videoPathControl = GetDlgItem(m_hwnd, IDC_VIDEO_PATH);
	const HWND webPathControl = GetDlgItem(m_hwnd, IDC_WEB_PATH);
	if (!videoPathControl || !webPathControl)
	{
		return false;
	}

	const int videoPathLength = GetWindowTextLengthW(videoPathControl);
	std::wstring videoPath(static_cast<size_t>(videoPathLength) + 1, L'\0');
	GetWindowTextW(videoPathControl, videoPath.data(), videoPathLength + 1);
	videoPath.resize(static_cast<size_t>(videoPathLength));
	settings.videoPath = std::move(videoPath);
	const int webPathLength = GetWindowTextLengthW(webPathControl);
	std::wstring webPath(static_cast<size_t>(webPathLength) + 1, L'\0');
	GetWindowTextW(webPathControl, webPath.data(), webPathLength + 1);
	webPath.resize(static_cast<size_t>(webPathLength));
	settings.webPackagePath = std::move(webPath);
	settings.muted = IsDlgButtonChecked(m_hwnd, IDC_MUTED) == BST_CHECKED;
	settings.pauseOnFullscreen = IsDlgButtonChecked(m_hwnd, IDC_PAUSE_FULLSCREEN) == BST_CHECKED;
	settings.pauseOnBattery = IsDlgButtonChecked(m_hwnd, IDC_PAUSE_BATTERY) == BST_CHECKED;
	settings.useWebMode = IsDlgButtonChecked(m_hwnd, IDC_WEB_MODE) == BST_CHECKED;
	settings.useVideoMode = !settings.useWebMode &&
		IsDlgButtonChecked(m_hwnd, IDC_VIDEO_MODE) == BST_CHECKED;

	const LRESULT selection = SendMessageW(m_displayMode, CB_GETCURSEL, 0, 0);
	settings.displayMode = selection == 0 ? DisplayMode::Span :
		selection == 2 ? DisplayMode::PerMonitor : DisplayMode::Clone;
	if (settings.displayMode == DisplayMode::PerMonitor)
	{
		if (m_monitorPaths.size() < m_monitors.size())
		{
			m_monitorPaths.resize(m_monitors.size());
		}
		if (!m_monitorPaths.empty() && m_monitorPaths[0].empty() && !settings.videoPath.empty())
		{
			m_monitorPaths[0] = settings.videoPath;
		}
		settings.perMonitorVideos = m_monitorPaths;
	}
	else
	{
		settings.perMonitorVideos.clear();
	}
	m_pendingSettings = settings;
	return true;
}

void SettingsWindow::UpdateMonitorRows()
{
	ListView_DeleteAllItems(m_monitorList);
	for (size_t i = 0; i < m_monitors.size(); ++i)
	{
		const auto& monitor = m_monitors[i];
		std::wstring name = monitor.deviceName;
		if (monitor.isPrimary)
		{
			name += L" (Primary)";
		}

		LVITEMW item = {};
		item.mask = LVIF_TEXT;
		item.iItem = static_cast<int>(i);
		item.pszText = name.data();
		ListView_InsertItem(m_monitorList, &item);

		const std::wstring resolution = std::to_wstring(monitor.width) + L" x " + std::to_wstring(monitor.height);
		ListView_SetItemText(m_monitorList, static_cast<int>(i), 1, const_cast<LPWSTR>(resolution.c_str()));
		const std::wstring& path = i < m_monitorPaths.size() ? m_monitorPaths[i] : std::wstring{};
		ListView_SetItemText(m_monitorList, static_cast<int>(i), 2, const_cast<LPWSTR>(path.c_str()));
	}
	if (!m_monitors.empty())
	{
		ListView_SetItemState(m_monitorList, 0, LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
	}
}

void SettingsWindow::BrowseVideoPath()
{
	wchar_t fileBuffer[32768] = {};
	GetWindowTextW(m_videoPath, fileBuffer, static_cast<int>(_countof(fileBuffer)));

	OPENFILENAMEW dialog = {};
	dialog.lStructSize = sizeof(dialog);
	dialog.hwndOwner = m_hwnd;
	dialog.lpstrFile = fileBuffer;
	dialog.nMaxFile = static_cast<DWORD>(_countof(fileBuffer));
	dialog.lpstrFilter = L"Video Files (*.mp4;*.wmv;*.avi)\0*.mp4;*.wmv;*.avi\0All Files (*.*)\0*.*\0\0";
	dialog.nFilterIndex = 1;
	dialog.Flags = OFN_PATHMUSTEXIST | OFN_FILEMUSTEXIST | OFN_NOCHANGEDIR;
	if (GetOpenFileNameW(&dialog))
	{
		const LRESULT selection = SendMessageW(m_displayMode, CB_GETCURSEL, 0, 0);
		if (selection == 2)
		{
			const int selected = ListView_GetNextItem(m_monitorList, -1, LVNI_SELECTED);
			if (selected < 0 || static_cast<size_t>(selected) >= m_monitors.size())
			{
				ShowError(L"Select a display first.");
				return;
			}
			if (m_monitorPaths.size() < m_monitors.size())
			{
				m_monitorPaths.resize(m_monitors.size());
			}
			m_monitorPaths[static_cast<size_t>(selected)] = fileBuffer;
			UpdateMonitorRows();
			ListView_SetItemState(m_monitorList, selected, LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
		}
		else
		{
			m_pendingSettings.videoPath = fileBuffer;
			SetWindowTextW(m_videoPath, fileBuffer);
		}
		m_pendingSettings.useVideoMode = true;
		m_pendingSettings.useWebMode = false;
		CheckDlgButton(m_hwnd, IDC_VIDEO_MODE, BST_CHECKED);
		CheckDlgButton(m_hwnd, IDC_WEB_MODE, BST_UNCHECKED);
		CheckDlgButton(m_hwnd, IDC_MODE_BALL, BST_UNCHECKED);
		UpdateWallpaperFields();
	}
}

void SettingsWindow::BrowseWebPackage()
{
	wchar_t displayName[MAX_PATH] = {};
	BROWSEINFOW dialog = {};
	dialog.hwndOwner = m_hwnd;
	dialog.pszDisplayName = displayName;
	dialog.lpszTitle = L"Select a local folder containing index.html";
	dialog.ulFlags = BIF_RETURNONLYFSDIRS | BIF_NEWDIALOGSTYLE;

	PIDLIST_ABSOLUTE selectedFolder = SHBrowseForFolderW(&dialog);
	if (!selectedFolder)
	{
		return;
	}

	wchar_t path[MAX_PATH] = {};
	const bool resolved = SHGetPathFromIDListW(selectedFolder, path) != FALSE;
	CoTaskMemFree(selectedFolder);
	if (!resolved)
	{
		ShowError(L"Could not read the selected Web package folder.");
		return;
	}

	SetWindowTextW(m_webPath, path);
	m_pendingSettings.useWebMode = true;
	m_pendingSettings.useVideoMode = false;
	CheckDlgButton(m_hwnd, IDC_WEB_MODE, BST_CHECKED);
	CheckDlgButton(m_hwnd, IDC_VIDEO_MODE, BST_UNCHECKED);
	CheckDlgButton(m_hwnd, IDC_MODE_BALL, BST_UNCHECKED);
	UpdateWallpaperFields();
}

void SettingsWindow::ChooseMonitorVideo()
{
	const int selected = ListView_GetNextItem(m_monitorList, -1, LVNI_SELECTED);
	if (selected < 0 || static_cast<size_t>(selected) >= m_monitors.size())
	{
		ShowError(L"Select a display first.");
		return;
	}

	wchar_t fileBuffer[32768] = {};
	OPENFILENAMEW dialog = {};
	dialog.lStructSize = sizeof(dialog);
	dialog.hwndOwner = m_hwnd;
	dialog.lpstrFile = fileBuffer;
	dialog.nMaxFile = static_cast<DWORD>(_countof(fileBuffer));
	dialog.lpstrFilter = L"Video Files (*.mp4;*.wmv;*.avi)\0*.mp4;*.wmv;*.avi\0All Files (*.*)\0*.*\0\0";
	dialog.nFilterIndex = 1;
	dialog.Flags = OFN_PATHMUSTEXIST | OFN_FILEMUSTEXIST | OFN_NOCHANGEDIR;
	if (!GetOpenFileNameW(&dialog))
	{
		return;
	}

	if (m_monitorPaths.size() < m_monitors.size())
	{
		m_monitorPaths.resize(m_monitors.size());
	}
	m_monitorPaths[static_cast<size_t>(selected)] = fileBuffer;
	m_pendingSettings.useVideoMode = true;
	m_pendingSettings.useWebMode = false;
	CheckDlgButton(m_hwnd, IDC_VIDEO_MODE, BST_CHECKED);
	CheckDlgButton(m_hwnd, IDC_WEB_MODE, BST_UNCHECKED);
	CheckDlgButton(m_hwnd, IDC_MODE_BALL, BST_UNCHECKED);
	UpdateWallpaperFields();
	UpdateMonitorRows();
	ListView_SetItemState(m_monitorList, selected, LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
}

void SettingsWindow::PreviewVideo()
{
	AppSettings preview = m_pendingSettings;
	if (!ReadControls(preview))
	{
		ShowError(L"Could not read the selected video settings.");
		return;
	}
	preview.useVideoMode = true;
	preview.useWebMode = false;
	CheckDlgButton(m_hwnd, IDC_VIDEO_MODE, BST_CHECKED);
	CheckDlgButton(m_hwnd, IDC_WEB_MODE, BST_UNCHECKED);
	CheckDlgButton(m_hwnd, IDC_MODE_BALL, BST_UNCHECKED);
	UpdateWallpaperFields();
	SetWindowTextW(m_videoPath, preview.videoPath.c_str());

	std::wstring error;
	if (m_togglePause)
	{
		m_togglePause();
	}
	Sleep(50);
	if (!m_apply || !m_apply(preview, false, error))
	{
		if (m_togglePause)
		{
			m_togglePause();
		}
		ShowError(error.empty() ? L"Could not apply the preview settings." : error);
		return;
	}
	m_previewed = true;
	if (m_togglePause)
	{
		m_togglePause();
	}
}

void SettingsWindow::SaveAndClose()
{
	AppSettings settings = m_pendingSettings;
	if (!ReadControls(settings))
	{
		ShowError(L"Could not read the selected video settings.");
		return;
	}
	const bool startupEnabled = IsDlgButtonChecked(m_hwnd, IDC_STARTUP) == BST_CHECKED;

	StartupManager startupManager;
	std::wstring error;
	if (startupEnabled != m_initialStartupEnabled && !startupManager.SetEnabled(startupEnabled, error))
	{
		ShowError(error);
		return;
	}

	if (!m_apply || !m_apply(settings, true, error))
	{
		if (startupEnabled != m_initialStartupEnabled)
		{
			std::wstring rollbackError;
			if (!startupManager.SetEnabled(m_initialStartupEnabled, rollbackError))
			{
				ShowError(error + L"\nCould not restore the startup setting: " + rollbackError);
				return;
			}
		}
		ShowError(error.empty() ? L"Could not save settings." : error);
		return;
	}

	m_previewed = false;
	DestroyWindow(m_hwnd);
}

void SettingsWindow::CancelAndClose()
{
	if (m_previewed && m_apply)
	{
		std::wstring error;
		if (!m_apply(m_initialSettings, false, error))
		{
			ShowError(L"Could not restore the previous wallpaper settings: " + error);
			return;
		}
	}
	m_previewed = false;
	DestroyWindow(m_hwnd);
}

void SettingsWindow::UpdateMemoryLabel()
{
	PROCESS_MEMORY_COUNTERS counters = {};
	counters.cb = sizeof(counters);
	if (GetProcessMemoryInfo(GetCurrentProcess(), &counters, sizeof(counters)))
	{
		const unsigned long long megabytes = static_cast<unsigned long long>(counters.WorkingSetSize / (1024 * 1024));
		const std::wstring text = L"Memory: " + std::to_wstring(megabytes) + L" MB";
		SetWindowTextW(m_memoryLabel, text.c_str());
	}
	else
	{
		SetWindowTextW(m_memoryLabel, L"Memory: unavailable");
	}
}

void SettingsWindow::UpdatePauseButton()
{
	SetWindowTextW(m_pauseButton, L"Pause wallpaper");
}

void SettingsWindow::ShowError(const std::wstring& message) const
{
	MessageBoxW(m_hwnd, message.c_str(), L"LiveWallpaperMVP", MB_OK | MB_ICONERROR);
}

LRESULT CALLBACK SettingsWindow::WindowProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam)
{
	SettingsWindow* self = reinterpret_cast<SettingsWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
	if (message == WM_NCCREATE)
	{
		const auto* create = reinterpret_cast<const CREATESTRUCTW*>(lParam);
		self = static_cast<SettingsWindow*>(create->lpCreateParams);
		SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
		self->m_hwnd = hwnd;
	}
	if (self)
	{
		return self->HandleMessage(message, wParam, lParam);
	}
	return DefWindowProcW(hwnd, message, wParam, lParam);
}

LRESULT SettingsWindow::HandleMessage(UINT message, WPARAM wParam, LPARAM lParam)
{
	switch (message)
	{
	case WM_CREATE:
		m_dpi = GetDpiForWindow(m_hwnd);
		if (m_dpi == 0)
		{
			m_dpi = GetDpiForSystem();
		}
		ApplyWindowTheme();
		return CreateControls() ? 0 : -1;

	case WM_SIZE:
		LayoutControls();
		return 0;

	case WM_GETMINMAXINFO:
	{
		auto* limits = reinterpret_cast<MINMAXINFO*>(lParam);
		limits->ptMinTrackSize.x = ScaleForDpi(820, m_dpi);
		limits->ptMinTrackSize.y = ScaleForDpi(620, m_dpi);
		return 0;
	}

	case WM_DPICHANGED:
		m_dpi = HIWORD(wParam);
		if (m_dpi == 0)
		{
			m_dpi = GetDpiForSystem();
		}
		if (const RECT* suggested = reinterpret_cast<const RECT*>(lParam))
		{
			SetWindowPos(
				m_hwnd,
				nullptr,
				suggested->left,
				suggested->top,
				suggested->right - suggested->left,
				suggested->bottom - suggested->top,
				SWP_NOZORDER | SWP_NOACTIVATE
			);
		}
		RefreshFont();
		LayoutControls();
		return 0;

	case WM_SETTINGCHANGE:
	case WM_SYSCOLORCHANGE:
	case WM_THEMECHANGED:
		ApplyWindowTheme();
		InvalidateRect(m_hwnd, nullptr, TRUE);
		return DefWindowProcW(m_hwnd, message, wParam, lParam);

	case WM_COMMAND:
		switch (LOWORD(wParam))
		{
		case IDC_VIDEO_PATH:
			if (HIWORD(wParam) == EN_CHANGE)
			{
				const HWND videoPathControl = reinterpret_cast<HWND>(lParam);
				if (videoPathControl)
				{
					const int length = GetWindowTextLengthW(videoPathControl);
					std::wstring path(static_cast<size_t>(length) + 1, L'\0');
					GetWindowTextW(videoPathControl, path.data(), length + 1);
					path.resize(static_cast<size_t>(length));
					m_pendingSettings.videoPath = std::move(path);
				}
			}
			return 0;
		case IDC_WEB_PATH:
			if (HIWORD(wParam) == EN_CHANGE)
			{
				const HWND webPathControl = reinterpret_cast<HWND>(lParam);
				if (webPathControl)
				{
					const int length = GetWindowTextLengthW(webPathControl);
					std::wstring path(static_cast<size_t>(length) + 1, L'\0');
					GetWindowTextW(webPathControl, path.data(), length + 1);
					path.resize(static_cast<size_t>(length));
					m_pendingSettings.webPackagePath = std::move(path);
				}
			}
			return 0;
		case IDC_NAV_WALLPAPER: ShowPage(Page::Wallpaper); return 0;
		case IDC_NAV_DISPLAY: ShowPage(Page::Display); return 0;
		case IDC_NAV_PERFORMANCE: ShowPage(Page::Performance); return 0;
		case IDC_NAV_GENERAL: ShowPage(Page::General); return 0;
		case IDC_BROWSE_VIDEO: BrowseVideoPath(); return 0;
		case IDC_BROWSE_WEB: BrowseWebPackage(); return 0;
		case IDC_PREVIEW_VIDEO: PreviewVideo(); return 0;
		case IDC_MONITOR_VIDEO: ChooseMonitorVideo(); return 0;
		case IDC_MODE_BALL:
		case IDC_VIDEO_MODE:
		case IDC_WEB_MODE:
			if (HIWORD(wParam) == BN_CLICKED)
			{
				m_pendingSettings.useVideoMode = IsDlgButtonChecked(m_hwnd, IDC_VIDEO_MODE) == BST_CHECKED;
				m_pendingSettings.useWebMode = IsDlgButtonChecked(m_hwnd, IDC_WEB_MODE) == BST_CHECKED;
				UpdateWallpaperFields();
			}
			return 0;
		case IDC_PROJECT_LINK:
		{
			HINSTANCE result = ShellExecuteW(
				m_hwnd,
				L"open",
				L"https://github.com/noone313/8K-WALL",
				nullptr,
				nullptr,
				SW_SHOWNORMAL
			);
			if (reinterpret_cast<INT_PTR>(result) <= 32)
			{
				ShowError(L"Could not open the project website.");
			}
			return 0;
		}
		case IDC_DISPLAY_MODE:
			if (HIWORD(wParam) == CBN_SELCHANGE)
			{
				UpdateDisplayDescription();
				if (SendMessageW(m_displayMode, CB_GETCURSEL, 0, 0) == 2)
				{
					if (m_monitorPaths.size() < m_monitors.size())
					{
						m_monitorPaths.resize(m_monitors.size());
					}
					if (!m_monitorPaths.empty() && m_monitorPaths[0].empty() && !m_pendingSettings.videoPath.empty())
					{
						m_monitorPaths[0] = m_pendingSettings.videoPath;
					}
					UpdateMonitorRows();
				}
			}
			return 0;
		case IDC_TOGGLE_PAUSE:
		{
			const bool paused = m_togglePause ? m_togglePause() : false;
			SetWindowTextW(m_pauseButton, paused ? L"Resume wallpaper" : L"Pause wallpaper");
			return 0;
		}
		case IDC_RESET:
			m_monitorPaths.clear();
			PopulateControls(AppSettings{});
			CheckDlgButton(m_hwnd, IDC_STARTUP, BST_UNCHECKED);
			UpdateMonitorRows();
			return 0;
		case IDC_SAVE: SaveAndClose(); return 0;
		case IDC_CANCEL: CancelAndClose(); return 0;
		default: break;
		}
		break;

	case WM_TIMER:
		if (wParam == MEMORY_TIMER_ID)
		{
			UpdateMemoryLabel();
			return 0;
		}
		break;

	case WM_CLOSE:
		CancelAndClose();
		return 0;

	case WM_NCDESTROY:
	{
		const HWND destroyedWindow = m_hwnd;
		KillTimer(destroyedWindow, MEMORY_TIMER_ID);
		SetWindowLongPtrW(destroyedWindow, GWLP_USERDATA, 0);
		m_hwnd = nullptr;
		if (m_font)
		{
			DeleteObject(m_font);
			m_font = nullptr;
		}
		return DefWindowProcW(destroyedWindow, message, wParam, lParam);
	}
	}
	return DefWindowProcW(m_hwnd, message, wParam, lParam);
}
