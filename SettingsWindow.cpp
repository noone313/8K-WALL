#include "SettingsWindow.h"

#include "Log.h"
#include "StartupManager.h"
#include "WebWallpaperEngine.h"
#include "resource.h"

#include <dwmapi.h>
#include <psapi.h>
#include <shellapi.h>
#include <shlobj.h>
#include <wrl/client.h>

#include <algorithm>
#include <cwctype>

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

	bool PickPath(HWND owner, bool pickFolder, std::wstring& selectedPath, std::wstring& error)
	{
		selectedPath.clear();
		error.clear();

		Microsoft::WRL::ComPtr<IFileOpenDialog> dialog;
		HRESULT hr = CoCreateInstance(
			CLSID_FileOpenDialog,
			nullptr,
			CLSCTX_INPROC_SERVER,
			IID_PPV_ARGS(dialog.GetAddressOf())
		);
		if (FAILED(hr))
		{
			error = L"Could not open the file picker.";
			return false;
		}

		FILEOPENDIALOGOPTIONS options = {};
		hr = dialog->GetOptions(&options);
		if (FAILED(hr))
		{
			error = L"Could not configure the file picker.";
			return false;
		}
		options |= FOS_FORCEFILESYSTEM | FOS_PATHMUSTEXIST | FOS_NOCHANGEDIR;
		if (pickFolder)
		{
			options |= FOS_PICKFOLDERS;
		}
		else
		{
			options |= FOS_FILEMUSTEXIST;
		}
		hr = dialog->SetOptions(options);
		if (FAILED(hr))
		{
			error = L"Could not configure the file picker.";
			return false;
		}

		if (pickFolder)
		{
			hr = dialog->SetTitle(L"Select a Web package folder");
		}
		else
		{
			static const COMDLG_FILTERSPEC filters[] = {
				{ L"Video files", L"*.mp4;*.wmv;*.avi;*.mkv" },
				{ L"All files", L"*.*" }
			};
			hr = dialog->SetTitle(L"Select a video wallpaper");
			if (SUCCEEDED(hr))
			{
				hr = dialog->SetFileTypes(static_cast<UINT>(_countof(filters)), filters);
			}
			if (SUCCEEDED(hr))
			{
				hr = dialog->SetFileTypeIndex(1);
			}
		}
		if (FAILED(hr))
		{
			error = L"Could not configure the file picker.";
			return false;
		}

		hr = dialog->Show(owner);
		if (hr == HRESULT_FROM_WIN32(ERROR_CANCELLED))
		{
			return false;
		}
		if (FAILED(hr))
		{
			error = L"The file picker could not complete.";
			return false;
		}

		Microsoft::WRL::ComPtr<IShellItem> item;
		hr = dialog->GetResult(&item);
		if (FAILED(hr))
		{
			error = L"Could not read the selected path.";
			return false;
		}

		PWSTR path = nullptr;
		hr = item->GetDisplayName(SIGDN_FILESYSPATH, &path);
		if (FAILED(hr) || !path)
		{
			if (path)
			{
				CoTaskMemFree(path);
			}
			error = L"Could not read the selected path.";
			return false;
		}
		selectedPath = path;
		CoTaskMemFree(path);
		return true;
	}

	bool SettingsEqual(const AppSettings& left, const AppSettings& right)
	{
		return left.videoPath == right.videoPath &&
			left.webPackagePath == right.webPackagePath &&
			left.displayMode == right.displayMode &&
			left.useVideoMode == right.useVideoMode &&
			left.useWebMode == right.useWebMode &&
			left.pauseOnFullscreen == right.pauseOnFullscreen &&
			left.pauseOnBattery == right.pauseOnBattery &&
			left.muted == right.muted &&
			left.perMonitorVideos == right.perMonitorVideos;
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

	COLORREF MixColors(COLORREF foreground, COLORREF background, unsigned int foregroundPercent)
	{
		const unsigned int backgroundPercent = 100 - foregroundPercent;
		return RGB(
			(GetRValue(foreground) * foregroundPercent + GetRValue(background) * backgroundPercent) / 100,
			(GetGValue(foreground) * foregroundPercent + GetGValue(background) * backgroundPercent) / 100,
			(GetBValue(foreground) * foregroundPercent + GetBValue(background) * backgroundPercent) / 100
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
	controls.dwICC = ICC_LISTVIEW_CLASSES | ICC_WIN95_CLASSES;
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
	windowClass.hbrBackground = nullptr;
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

	if (!RestoreWindowPlacement())
	{
		HMONITOR monitor = MonitorFromWindow(m_owner ? m_owner : m_hwnd, MONITOR_DEFAULTTOPRIMARY);
		MONITORINFO info = {};
		info.cbSize = sizeof(info);
		RECT windowRect = {};
		if (monitor && GetMonitorInfoW(monitor, &info) && GetWindowRect(m_hwnd, &windowRect))
		{
			const int width = windowRect.right - windowRect.left;
			const int height = windowRect.bottom - windowRect.top;
			const int x = info.rcWork.left + ((info.rcWork.right - info.rcWork.left) - width) / 2;
			const int y = info.rcWork.top + ((info.rcWork.bottom - info.rcWork.top) - height) / 2;
			SetWindowPos(m_hwnd, nullptr, x, y, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
		}
	}
	ShowWindow(m_hwnd, SW_SHOWNORMAL);
	UpdateWindow(m_hwnd);
	SetForegroundWindow(m_hwnd);
	return true;
}

bool SettingsWindow::CreateControls()
{
	AddControl(m_hwnd, L"STATIC", L"LiveWallpaperMVP", SS_LEFT, 64, 24, 140, 32, 108);
	AddControl(m_hwnd, L"BUTTON", L"&Wallpaper", BS_OWNERDRAW | WS_GROUP | WS_TABSTOP, 16, 84, 184, 48, IDC_NAV_WALLPAPER);
	AddControl(m_hwnd, L"BUTTON", L"&Display", BS_OWNERDRAW | WS_TABSTOP, 16, 140, 184, 48, IDC_NAV_DISPLAY);
	AddControl(m_hwnd, L"BUTTON", L"Per&formance", BS_OWNERDRAW | WS_TABSTOP, 16, 196, 184, 48, IDC_NAV_PERFORMANCE);
	AddControl(m_hwnd, L"BUTTON", L"&General", BS_OWNERDRAW | WS_TABSTOP, 16, 252, 184, 48, IDC_NAV_GENERAL);

	AddControl(m_hwnd, L"STATIC", L"Wallpaper", SS_LEFT, 224, 28, 500, 32, IDC_PAGE_TITLE);
	AddControl(m_hwnd, L"STATIC", L"Choose how your desktop looks.", SS_LEFT, 224, 64, 520, 24, IDC_PAGE_DESCRIPTION);

	AddControl(
		m_hwnd,
		L"BUTTON",
		L"Animated Ball\nLow resource usage",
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
		L"&Video\nPlay a local video",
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
		L"Web &page\nHTML, Canvas & WebGL",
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
	AddControl(m_hwnd, L"BUTTON", L"&Browse...", BS_OWNERDRAW | WS_TABSTOP, 664, 240, 92, 30, IDC_BROWSE_VIDEO);
	AddControl(m_hwnd, L"BUTTON", L"P&review", BS_OWNERDRAW | WS_TABSTOP, 664, 280, 92, 30, IDC_PREVIEW_VIDEO);
	AddControl(m_hwnd, L"STATIC", L"", SS_LEFT, 224, 340, 532, 36, IDC_VIDEO_ERROR);

	AddControl(m_hwnd, L"STATIC", L"Web package folder:", SS_LEFT, 224, 212, 180, 24, 104);
	m_webPath = AddControl(m_hwnd, L"EDIT", L"", WS_BORDER | ES_AUTOHSCROLL | WS_TABSTOP, 224, 240, 430, 30, IDC_WEB_PATH);
	AddControl(m_hwnd, L"BUTTON", L"&Browse...", BS_OWNERDRAW | WS_TABSTOP, 664, 240, 92, 30, IDC_BROWSE_WEB);
	AddControl(m_hwnd, L"STATIC", L"", SS_LEFT, 224, 300, 532, 36, IDC_WEB_ERROR);

	AddControl(m_hwnd, L"STATIC", L"Display mode:", SS_LEFT, 224, 112, 120, 26, 102);
	m_displayMode = AddControl(m_hwnd, L"COMBOBOX", L"", CBS_DROPDOWNLIST | WS_VSCROLL | WS_TABSTOP, 224, 144, 200, 150, IDC_DISPLAY_MODE);
	SendMessageW(m_displayMode, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"Span"));
	SendMessageW(m_displayMode, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"Clone"));
	SendMessageW(m_displayMode, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"Per monitor"));
	AddControl(m_hwnd, L"STATIC", L"", SS_LEFT, 440, 144, 316, 44, IDC_DISPLAY_DESCRIPTION);
	AddControl(m_hwnd, L"STATIC", L"", SS_LEFT, 224, 520, 532, 30, IDC_DISPLAY_ERROR);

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

	AddControl(m_hwnd, L"BUTTON", L"Choose video for selected display...", BS_OWNERDRAW | WS_TABSTOP, 224, 484, 300, 32, IDC_MONITOR_VIDEO);

	AddControl(m_hwnd, L"BUTTON", L"Pause on &fullscreen", BS_AUTOCHECKBOX | WS_TABSTOP, 224, 112, 360, 32, IDC_PAUSE_FULLSCREEN);
	AddControl(m_hwnd, L"BUTTON", L"Pause on &battery", BS_AUTOCHECKBOX | WS_TABSTOP, 224, 156, 360, 32, IDC_PAUSE_BATTERY);
	AddControl(m_hwnd, L"BUTTON", L"&Mute audio", BS_AUTOCHECKBOX | WS_TABSTOP, 224, 200, 360, 32, IDC_MUTED);
	m_pauseButton = AddControl(m_hwnd, L"BUTTON", L"Pause wallpaper", BS_OWNERDRAW | WS_TABSTOP, 224, 260, 180, 32, IDC_TOGGLE_PAUSE);

	AddControl(m_hwnd, L"BUTTON", L"Run at Windows startup", BS_AUTOCHECKBOX | WS_TABSTOP, 224, 112, 360, 32, IDC_STARTUP);
	AddControl(m_hwnd, L"STATIC", L"About LiveWallpaperMVP", SS_LEFT, 224, 176, 360, 28, 109);
	wchar_t versionText[64] = {};
	if (LoadStringW(m_instance, IDS_APP_VERSION, versionText, static_cast<int>(_countof(versionText))) == 0)
	{
		wcscpy_s(versionText, L"Version 1.0");
	}
	AddControl(m_hwnd, L"STATIC", versionText, SS_LEFT, 224, 212, 180, 24, 103);
	AddControl(m_hwnd, L"BUTTON", L"Open project on GitHub", BS_OWNERDRAW | WS_TABSTOP, 224, 252, 220, 32, IDC_PROJECT_LINK);
	AddControl(m_hwnd, L"BUTTON", L"Reset to defaults...", BS_OWNERDRAW | WS_TABSTOP, 224, 312, 220, 32, IDC_RESET);

	m_memoryLabel = AddControl(m_hwnd, L"STATIC", L"Memory: -- MB", SS_LEFT, 224, 0, 180, 24, IDC_MEMORY);
	m_statusLabel = AddControl(m_hwnd, L"STATIC", L"Ready", SS_LEFT, 224, 0, 360, 24, IDC_STATUS);
	AddControl(m_hwnd, L"BUTTON", L"&Apply", BS_OWNERDRAW | WS_TABSTOP, 0, 0, 92, 34, IDC_APPLY);
	AddControl(m_hwnd, L"BUTTON", L"&OK", BS_OWNERDRAW | WS_TABSTOP, 0, 0, 92, 34, IDC_SAVE);
	AddControl(m_hwnd, L"BUTTON", L"&Cancel", BS_OWNERDRAW | WS_TABSTOP, 0, 0, 92, 34, IDC_CANCEL);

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
	EnableWindow(GetDlgItem(m_hwnd, IDC_APPLY), FALSE);
	CreateTooltips();
	DragAcceptFiles(m_hwnd, TRUE);
	struct SubclassContext
	{
		SettingsWindow* self;
		bool succeeded;
	} subclassContext = { this, true };
	EnumChildWindows(
		m_hwnd,
		[](HWND control, LPARAM parameter) -> BOOL
		{
			auto* context = reinterpret_cast<SubclassContext*>(parameter);
			if (!SetWindowSubclass(
				control,
				SettingsWindow::ControlSubclassProc,
				1,
				reinterpret_cast<DWORD_PTR>(context->self)
			))
			{
				context->succeeded = false;
				return FALSE;
			}
			return TRUE;
		},
		reinterpret_cast<LPARAM>(&subclassContext)
	);
	if (!subclassContext.succeeded)
	{
		LwLog(L"SettingsWindow: failed to install keyboard handling on child controls");
		return false;
	}
	UpdateDirtyState();
	SetTimer(m_hwnd, MEMORY_TIMER_ID, 1000, nullptr);
	return true;
}

void SettingsWindow::ApplyWindowTheme()
{
	HIGHCONTRASTW highContrast = {};
	highContrast.cbSize = sizeof(highContrast);
	m_highContrast =
		SystemParametersInfoW(SPI_GETHIGHCONTRAST, sizeof(highContrast), &highContrast, 0) &&
		(highContrast.dwFlags & HCF_HIGHCONTRASTON) != 0;

	m_darkMode = IsDarkModePreferred() && !m_highContrast;
	const BOOL darkMode = m_darkMode ? TRUE : FALSE;
	DwmSetWindowAttribute(m_hwnd, DWMWA_USE_IMMERSIVE_DARK_MODE, &darkMode, sizeof(darkMode));

	if (!m_highContrast)
	{
		const DWM_WINDOW_CORNER_PREFERENCE corners = DWMWCP_ROUND;
		DwmSetWindowAttribute(m_hwnd, DWMWA_WINDOW_CORNER_PREFERENCE, &corners, sizeof(corners));
		const DWORD backdrop = 2;
		DwmSetWindowAttribute(m_hwnd, DWMWA_SYSTEMBACKDROP_TYPE, &backdrop, sizeof(backdrop));
	}
	else
	{
		const DWORD backdrop = 1;
		DwmSetWindowAttribute(m_hwnd, DWMWA_SYSTEMBACKDROP_TYPE, &backdrop, sizeof(backdrop));
	}
	UpdateThemeResources();
}

void SettingsWindow::UpdateThemeResources()
{
	DWORD colorization = 0;
	BOOL opaqueBlend = FALSE;
	if (SUCCEEDED(DwmGetColorizationColor(&colorization, &opaqueBlend)))
	{
		UNREFERENCED_PARAMETER(opaqueBlend);
		m_accentColor = RGB(
			(colorization >> 16) & 0xFF,
			(colorization >> 8) & 0xFF,
			colorization & 0xFF
		);
	}
	else
	{
		m_accentColor = GetSysColor(COLOR_HOTLIGHT);
	}

	if (m_highContrast)
	{
		m_backgroundColor = GetSysColor(COLOR_WINDOW);
		m_sidebarColor = GetSysColor(COLOR_3DFACE);
		m_surfaceColor = GetSysColor(COLOR_WINDOW);
		m_textColor = GetSysColor(COLOR_WINDOWTEXT);
		m_mutedTextColor = m_textColor;
		m_accentColor = GetSysColor(COLOR_HIGHLIGHT);
		m_borderColor = GetSysColor(COLOR_WINDOWTEXT);
	}
	else if (m_darkMode)
	{
		m_backgroundColor = RGB(27, 28, 31);
		m_sidebarColor = RGB(23, 24, 27);
		m_surfaceColor = RGB(36, 38, 42);
		m_textColor = RGB(240, 241, 243);
		m_mutedTextColor = RGB(166, 170, 177);
		m_borderColor = RGB(54, 57, 62);
	}
	else
	{
		m_backgroundColor = RGB(246, 247, 249);
		m_sidebarColor = RGB(239, 241, 244);
		m_surfaceColor = RGB(255, 255, 255);
		m_textColor = RGB(34, 36, 40);
		m_mutedTextColor = RGB(100, 106, 115);
		m_borderColor = RGB(225, 228, 233);
	}

	const auto replaceBrush = [](HBRUSH& brush, COLORREF color, int fallbackColor)
	{
		if (brush && brush != GetSysColorBrush(fallbackColor))
		{
			DeleteObject(brush);
		}
		brush = CreateSolidBrush(color);
		if (!brush)
		{
			brush = GetSysColorBrush(fallbackColor);
		}
	};
	replaceBrush(m_backgroundBrush, m_backgroundColor, COLOR_WINDOW);
	replaceBrush(m_sidebarBrush, m_sidebarColor, COLOR_3DFACE);
	replaceBrush(m_surfaceBrush, m_surfaceColor, COLOR_WINDOW);

	if (m_monitorList)
	{
		ListView_SetBkColor(m_monitorList, m_surfaceColor);
		ListView_SetTextBkColor(m_monitorList, m_surfaceColor);
		ListView_SetTextColor(m_monitorList, m_textColor);
	}
	if (m_hwnd)
	{
		InvalidateRect(m_hwnd, nullptr, TRUE);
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
	LOGFONTW headingDescription = {};
	GetObjectW(m_font, sizeof(headingDescription), &headingDescription);
	headingDescription.lfHeight = MulDiv(headingDescription.lfHeight, 13, 9);
	headingDescription.lfWeight = FW_SEMIBOLD;
	HFONT headingFont = CreateFontIndirectW(&headingDescription);
	HFONT previousHeadingFont = m_headingFont;
	if (headingFont)
	{
		m_headingFont = headingFont;
	}
	EnumChildWindows(
		m_hwnd,
		[](HWND control, LPARAM fontParameter) -> BOOL
		{
			SendMessageW(control, WM_SETFONT, static_cast<WPARAM>(fontParameter), TRUE);
			return TRUE;
		},
		reinterpret_cast<LPARAM>(m_font)
	);
	if (m_headingFont)
	{
		SendMessageW(GetDlgItem(m_hwnd, IDC_PAGE_TITLE), WM_SETFONT, reinterpret_cast<WPARAM>(m_headingFont), TRUE);
		SendMessageW(GetDlgItem(m_hwnd, 108), WM_SETFONT, reinterpret_cast<WPARAM>(m_headingFont), TRUE);
		SendMessageW(GetDlgItem(m_hwnd, 109), WM_SETFONT, reinterpret_cast<WPARAM>(m_headingFont), TRUE);
	}
	if (previousFont)
	{
		DeleteObject(previousFont);
	}
	if (previousHeadingFont && headingFont)
	{
		DeleteObject(previousHeadingFont);
	}
}

void SettingsWindow::LayoutControls()
{
	RECT client = {};
	GetClientRect(m_hwnd, &client);
	const int logicalWidth = MulDiv(client.right, 96, static_cast<int>(m_dpi));
	const int logicalHeight = MulDiv(client.bottom, 96, static_cast<int>(m_dpi));
	const int contentX = 240;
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

	move(108, 64, 24, 140, 36);
	move(IDC_NAV_WALLPAPER, 16, 88, 184, 48);
	move(IDC_NAV_DISPLAY, 16, 144, 184, 48);
	move(IDC_NAV_PERFORMANCE, 16, 200, 184, 48);
	move(IDC_NAV_GENERAL, 16, 256, 184, 48);
	move(IDC_PAGE_TITLE, contentX, 32, contentWidth, 36);
	move(IDC_PAGE_DESCRIPTION, contentX, 72, contentWidth, 24);

	move(IDC_MODE_BALL, contentX, 128, cardWidth, 88);
	move(IDC_VIDEO_MODE, contentX + cardWidth + cardGap, 128, cardWidth, 88);
	move(IDC_WEB_MODE, contentX + (cardWidth + cardGap) * 2, 128, cardWidth, 88);
	move(IDC_EMPTY_GUIDANCE, contentX, 232, contentWidth, 26);
	move(101, contentX, 268, contentWidth, 24);
	move(IDC_VIDEO_PATH, contentX, 296, contentWidth - 112, 34);
	move(IDC_BROWSE_VIDEO, contentX + contentWidth - 100, 296, 100, 34);
	move(IDC_PREVIEW_VIDEO, contentX + contentWidth - 100, 340, 100, 34);
	move(IDC_VIDEO_ERROR, contentX, 384, contentWidth, 36);
	move(104, contentX, 268, contentWidth, 24);
	move(IDC_WEB_PATH, contentX, 296, contentWidth - 112, 34);
	move(IDC_BROWSE_WEB, contentX + contentWidth - 100, 296, 100, 34);
	move(IDC_WEB_ERROR, contentX, 344, contentWidth, 36);

	move(102, contentX, 128, 180, 24);
	move(IDC_DISPLAY_MODE, contentX, 160, 200, 150);
	move(IDC_DISPLAY_DESCRIPTION, contentX + 220, 160, contentWidth - 220, 44);
	const int displayListY = 224;
	const int displayListHeight = (std::max)(120, footerY - displayListY - 112);
	move(IDC_MONITOR_LIST, contentX, displayListY, contentWidth, displayListHeight);
	move(IDC_MONITOR_VIDEO, contentX, displayListY + displayListHeight + 12, 300, 32);
	move(IDC_DISPLAY_ERROR, contentX, displayListY + displayListHeight + 48, contentWidth, 32);

	move(IDC_PAUSE_FULLSCREEN, contentX, 128, contentWidth, 36);
	move(IDC_PAUSE_BATTERY, contentX, 176, contentWidth, 36);
	move(IDC_MUTED, contentX, 224, contentWidth, 36);
	move(IDC_TOGGLE_PAUSE, contentX, 288, 200, 36);

	move(IDC_STARTUP, contentX, 128, contentWidth, 36);
	move(109, contentX, 200, contentWidth, 32);
	move(103, contentX, 240, contentWidth, 24);
	move(IDC_PROJECT_LINK, contentX, 280, 240, 36);
	move(IDC_RESET, contentX, 344, 240, 36);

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

void SettingsWindow::DrawCustomButton(const DRAWITEMSTRUCT& drawItem) const
{
	const int width = drawItem.rcItem.right - drawItem.rcItem.left;
	const int height = drawItem.rcItem.bottom - drawItem.rcItem.top;
	if (width <= 0 || height <= 0)
	{
		return;
	}

	HDC target = drawItem.hDC;
	HDC buffer = CreateCompatibleDC(target);
	HBITMAP bitmap = buffer ? CreateCompatibleBitmap(target, width, height) : nullptr;
	HGDIOBJ previousBitmap = bitmap ? SelectObject(buffer, bitmap) : nullptr;
	HDC dc = bitmap ? buffer : target;
	HGDIOBJ previousFont = GetCurrentObject(dc, OBJ_FONT);
	const int originX = bitmap ? 0 : drawItem.rcItem.left;
	const int originY = bitmap ? 0 : drawItem.rcItem.top;
	const RECT bounds = { originX, originY, originX + width, originY + height };
	const int id = static_cast<int>(drawItem.CtlID);
	const bool navigation = id == IDC_NAV_WALLPAPER || id == IDC_NAV_DISPLAY ||
		id == IDC_NAV_PERFORMANCE || id == IDC_NAV_GENERAL;
	const bool card = id == IDC_MODE_BALL || id == IDC_VIDEO_MODE || id == IDC_WEB_MODE;
	const bool primaryAction = id == IDC_APPLY || id == IDC_SAVE;

	bool selected = false;
	if (id == IDC_NAV_WALLPAPER) selected = m_activePage == Page::Wallpaper;
	else if (id == IDC_NAV_DISPLAY) selected = m_activePage == Page::Display;
	else if (id == IDC_NAV_PERFORMANCE) selected = m_activePage == Page::Performance;
	else if (id == IDC_NAV_GENERAL) selected = m_activePage == Page::General;
	else if (id == IDC_MODE_BALL) selected = m_wallpaperMode == WallpaperMode::Ball;
	else if (id == IDC_VIDEO_MODE) selected = m_wallpaperMode == WallpaperMode::Video;
	else if (id == IDC_WEB_MODE) selected = m_wallpaperMode == WallpaperMode::Web;

	COLORREF fillColor = navigation ? m_sidebarColor : m_surfaceColor;
	COLORREF textColor = m_textColor;
	COLORREF borderColor = navigation ? m_sidebarColor : m_borderColor;
	if (m_highContrast)
	{
		fillColor = selected || primaryAction ? GetSysColor(COLOR_HIGHLIGHT) : GetSysColor(COLOR_WINDOW);
		textColor = selected || primaryAction ? GetSysColor(COLOR_HIGHLIGHTTEXT) : GetSysColor(COLOR_WINDOWTEXT);
		borderColor = selected || primaryAction ? GetSysColor(COLOR_HIGHLIGHT) : GetSysColor(COLOR_WINDOWTEXT);
	}
	else if (primaryAction)
	{
		fillColor = m_accentColor;
		borderColor = m_accentColor;
		const int brightness =
			GetRValue(m_accentColor) * 299 +
			GetGValue(m_accentColor) * 587 +
			GetBValue(m_accentColor) * 114;
		textColor = brightness > 150000 ? RGB(20, 22, 24) : RGB(255, 255, 255);
	}
	else if (selected)
	{
		fillColor = MixColors(m_accentColor, fillColor, navigation ? 12 : (m_darkMode ? 22 : 8));
		textColor = navigation ? m_accentColor : m_textColor;
		borderColor = card ? m_accentColor : fillColor;
	}
	else if (navigation)
	{
		textColor = m_mutedTextColor;
	}
	if ((drawItem.itemState & ODS_DISABLED) != 0)
	{
		if (m_highContrast)
		{
			fillColor = GetSysColor(COLOR_BTNFACE);
			borderColor = GetSysColor(COLOR_GRAYTEXT);
			textColor = GetSysColor(COLOR_GRAYTEXT);
		}
		else
		{
			fillColor = MixColors(m_surfaceColor, m_backgroundColor, 55);
			borderColor = m_borderColor;
			textColor = m_mutedTextColor;
		}
	}
	if ((drawItem.itemState & ODS_SELECTED) != 0 && !m_highContrast)
	{
		fillColor = MixColors(m_accentColor, fillColor, 16);
	}

	SetBkMode(dc, TRANSPARENT);
	FillRect(dc, &bounds, m_backgroundBrush);
	HBRUSH fillBrush = CreateSolidBrush(fillColor);
	HPEN borderPen = CreatePen(PS_SOLID, ScaleForDpi(selected ? 2 : 1, m_dpi), borderColor);
	if (!fillBrush || !borderPen)
	{
		if (fillBrush)
		{
			DeleteObject(fillBrush);
		}
		if (borderPen)
		{
			DeleteObject(borderPen);
		}
		if (bitmap)
		{
			SelectObject(buffer, previousBitmap);
			DeleteObject(bitmap);
			DeleteDC(buffer);
		}
		LwLog(L"SettingsWindow: custom button drawing resources could not be allocated");
		FillRect(target, &drawItem.rcItem, GetSysColorBrush(COLOR_BTNFACE));
		return;
	}
	HGDIOBJ oldBrush = SelectObject(dc, fillBrush);
	HGDIOBJ oldPen = SelectObject(dc, borderPen);
	const int inset = navigation ? ScaleForDpi(2, m_dpi) : ScaleForDpi(1, m_dpi);
	const int radius = ScaleForDpi(navigation ? 9 : 12, m_dpi);
	RoundRect(
		dc,
		bounds.left + inset,
		bounds.top + inset,
		bounds.right - inset,
		bounds.bottom - inset,
		radius,
		radius
	);

	if (navigation)
	{
		if (selected && !m_highContrast)
		{
			HBRUSH accentBrush = CreateSolidBrush(m_accentColor);
			RECT accent = {
				bounds.left + ScaleForDpi(2, m_dpi),
				bounds.top + ScaleForDpi(10, m_dpi),
				bounds.left + ScaleForDpi(5, m_dpi),
				bounds.bottom - ScaleForDpi(10, m_dpi)
			};
			FillRect(dc, &accent, accentBrush);
			DeleteObject(accentBrush);
		}

		wchar_t label[64] = {};
		GetWindowTextW(drawItem.hwndItem, label, static_cast<int>(_countof(label)));
		SetTextColor(dc, textColor);
		SelectObject(dc, m_font);
		RECT labelRect = bounds;
		labelRect.left += ScaleForDpi(22, m_dpi);
		labelRect.right -= ScaleForDpi(10, m_dpi);
		DrawTextW(dc, label, -1, &labelRect, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_HIDEPREFIX);
	}
	else if (card)
	{
		const int iconSize = ScaleForDpi(28, m_dpi);
		const int iconLeft = bounds.left + ScaleForDpi(14, m_dpi);
		const int iconTop = bounds.top + (height - iconSize) / 2;
		HPEN iconPen = CreatePen(PS_SOLID, ScaleForDpi(2, m_dpi), selected ? m_accentColor : m_mutedTextColor);
		HGDIOBJ previousIconPen = SelectObject(dc, iconPen);
		HGDIOBJ previousIconBrush = SelectObject(dc, GetStockObject(HOLLOW_BRUSH));
		if (id == IDC_MODE_BALL)
		{
			Ellipse(dc, iconLeft + ScaleForDpi(3, m_dpi), iconTop + ScaleForDpi(3, m_dpi),
				iconLeft + iconSize - ScaleForDpi(3, m_dpi), iconTop + iconSize - ScaleForDpi(3, m_dpi));
			Ellipse(dc, iconLeft + ScaleForDpi(10, m_dpi), iconTop + ScaleForDpi(10, m_dpi),
				iconLeft + ScaleForDpi(18, m_dpi), iconTop + ScaleForDpi(18, m_dpi));
		}
		else if (id == IDC_VIDEO_MODE)
		{
			RoundRect(dc, iconLeft + ScaleForDpi(1, m_dpi), iconTop + ScaleForDpi(4, m_dpi),
				iconLeft + iconSize - ScaleForDpi(1, m_dpi), iconTop + iconSize - ScaleForDpi(4, m_dpi),
				ScaleForDpi(5, m_dpi), ScaleForDpi(5, m_dpi));
			POINT play[] = {
				{ iconLeft + ScaleForDpi(11, m_dpi), iconTop + ScaleForDpi(9, m_dpi) },
				{ iconLeft + ScaleForDpi(11, m_dpi), iconTop + ScaleForDpi(19, m_dpi) },
				{ iconLeft + ScaleForDpi(19, m_dpi), iconTop + ScaleForDpi(14, m_dpi) }
			};
			HBRUSH playBrush = CreateSolidBrush(selected ? m_accentColor : m_mutedTextColor);
			SelectObject(dc, playBrush);
			Polygon(dc, play, static_cast<int>(_countof(play)));
			SelectObject(dc, GetStockObject(HOLLOW_BRUSH));
			DeleteObject(playBrush);
		}
		else
		{
			Ellipse(dc, iconLeft + ScaleForDpi(2, m_dpi), iconTop + ScaleForDpi(2, m_dpi),
				iconLeft + iconSize - ScaleForDpi(2, m_dpi), iconTop + iconSize - ScaleForDpi(2, m_dpi));
			MoveToEx(dc, iconLeft + ScaleForDpi(3, m_dpi), iconTop + ScaleForDpi(14, m_dpi), nullptr);
			LineTo(dc, iconLeft + iconSize - ScaleForDpi(3, m_dpi), iconTop + ScaleForDpi(14, m_dpi));
			Ellipse(dc, iconLeft + ScaleForDpi(9, m_dpi), iconTop + ScaleForDpi(2, m_dpi),
				iconLeft + ScaleForDpi(19, m_dpi), iconTop + iconSize - ScaleForDpi(2, m_dpi));
		}
		SelectObject(dc, previousIconBrush);
		SelectObject(dc, previousIconPen);
		DeleteObject(iconPen);

		wchar_t label[96] = {};
		GetWindowTextW(drawItem.hwndItem, label, static_cast<int>(_countof(label)));
		const std::wstring fullText(label);
		const size_t newline = fullText.find(L'\n');
		const std::wstring title = fullText.substr(0, newline);
		const std::wstring description = newline == std::wstring::npos ? L"" : fullText.substr(newline + 1);
		RECT titleRect = bounds;
		titleRect.left += ScaleForDpi(54, m_dpi);
		titleRect.top += ScaleForDpi(19, m_dpi);
		titleRect.right -= ScaleForDpi(8, m_dpi);
		titleRect.bottom = titleRect.top + ScaleForDpi(24, m_dpi);
		SetTextColor(dc, textColor);
		SelectObject(dc, m_headingFont ? m_headingFont : m_font);
		DrawTextW(dc, title.c_str(), -1, &titleRect, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_HIDEPREFIX);

		RECT descriptionRect = titleRect;
		descriptionRect.top += ScaleForDpi(24, m_dpi);
		descriptionRect.bottom = bounds.bottom - ScaleForDpi(8, m_dpi);
		const COLORREF descriptionColor = m_highContrast
			? (selected ? GetSysColor(COLOR_HIGHLIGHTTEXT) : GetSysColor(COLOR_WINDOWTEXT))
			: m_mutedTextColor;
		SetTextColor(dc, (drawItem.itemState & ODS_DISABLED) != 0 ? textColor : descriptionColor);
		SelectObject(dc, m_font);
		DrawTextW(dc, description.c_str(), -1, &descriptionRect, DT_LEFT | DT_TOP | DT_SINGLELINE | DT_HIDEPREFIX | DT_END_ELLIPSIS);
	}
	else
	{
		wchar_t label[128] = {};
		GetWindowTextW(drawItem.hwndItem, label, static_cast<int>(_countof(label)));
		SetTextColor(dc, textColor);
		SelectObject(dc, m_font);
		RECT labelRect = bounds;
		InflateRect(&labelRect, -ScaleForDpi(8, m_dpi), -ScaleForDpi(2, m_dpi));
		DrawTextW(dc, label, -1, &labelRect, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_HIDEPREFIX | DT_END_ELLIPSIS);
	}

	if ((drawItem.itemState & ODS_FOCUS) != 0)
	{
		RECT focusRect = bounds;
		InflateRect(&focusRect, -ScaleForDpi(6, m_dpi), -ScaleForDpi(6, m_dpi));
		DrawFocusRect(dc, &focusRect);
	}

	if (previousFont)
	{
		SelectObject(dc, previousFont);
	}
	SelectObject(dc, oldBrush);
	SelectObject(dc, oldPen);
	DeleteObject(fillBrush);
	DeleteObject(borderPen);
	if (bitmap)
	{
		BitBlt(target, drawItem.rcItem.left, drawItem.rcItem.top, width, height, dc, 0, 0, SRCCOPY);
		SelectObject(buffer, previousBitmap);
		DeleteObject(bitmap);
		DeleteDC(buffer);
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

	InvalidateRect(GetDlgItem(m_hwnd, IDC_NAV_WALLPAPER), nullptr, TRUE);
	InvalidateRect(GetDlgItem(m_hwnd, IDC_NAV_DISPLAY), nullptr, TRUE);
	InvalidateRect(GetDlgItem(m_hwnd, IDC_NAV_PERFORMANCE), nullptr, TRUE);
	InvalidateRect(GetDlgItem(m_hwnd, IDC_NAV_GENERAL), nullptr, TRUE);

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
	show(IDC_VIDEO_ERROR, wallpaperPage);
	show(104, wallpaperPage);
	show(IDC_WEB_PATH, wallpaperPage);
	show(IDC_BROWSE_WEB, wallpaperPage);
	show(IDC_WEB_ERROR, wallpaperPage);
	show(102, displayPage);
	show(IDC_DISPLAY_MODE, displayPage);
	show(IDC_DISPLAY_DESCRIPTION, displayPage);
	show(IDC_MONITOR_LIST, displayPage);
	show(IDC_MONITOR_VIDEO, displayPage);
	show(IDC_DISPLAY_ERROR, displayPage);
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
	UpdateValidation();
}

void SettingsWindow::SetWallpaperMode(WallpaperMode mode)
{
	m_wallpaperMode = mode;
	m_pendingSettings.useVideoMode = mode == WallpaperMode::Video;
	m_pendingSettings.useWebMode = mode == WallpaperMode::Web;
	CheckDlgButton(m_hwnd, IDC_MODE_BALL, mode == WallpaperMode::Ball ? BST_CHECKED : BST_UNCHECKED);
	CheckDlgButton(m_hwnd, IDC_VIDEO_MODE, mode == WallpaperMode::Video ? BST_CHECKED : BST_UNCHECKED);
	CheckDlgButton(m_hwnd, IDC_WEB_MODE, mode == WallpaperMode::Web ? BST_CHECKED : BST_UNCHECKED);
	InvalidateRect(GetDlgItem(m_hwnd, IDC_MODE_BALL), nullptr, TRUE);
	InvalidateRect(GetDlgItem(m_hwnd, IDC_VIDEO_MODE), nullptr, TRUE);
	InvalidateRect(GetDlgItem(m_hwnd, IDC_WEB_MODE), nullptr, TRUE);
	UpdateWallpaperFields();
	UpdateDirtyState();
}

void SettingsWindow::UpdateWallpaperFields()
{
	const bool videoSelected = m_wallpaperMode == WallpaperMode::Video;
	const bool webSelected = m_wallpaperMode == WallpaperMode::Web;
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

bool SettingsWindow::ValidateSettings(
	const AppSettings& settings,
	std::wstring& videoError,
	std::wstring& webError,
	std::wstring& displayError) const
{
	videoError.clear();
	webError.clear();
	displayError.clear();

	if (settings.useVideoMode)
	{
		if (settings.displayMode == DisplayMode::PerMonitor)
		{
			for (size_t i = 0; i < m_monitors.size(); ++i)
			{
				const std::wstring& overridePath = i < m_monitorPaths.size()
					? m_monitorPaths[i]
					: std::wstring{};
				const std::wstring& path = overridePath.empty() ? settings.videoPath : overridePath;
				const DWORD attributes = path.empty() ? INVALID_FILE_ATTRIBUTES : GetFileAttributesW(path.c_str());
				if (attributes == INVALID_FILE_ATTRIBUTES || (attributes & FILE_ATTRIBUTE_DIRECTORY) != 0)
				{
					displayError = path.empty()
						? L"Choose a video for each display or switch to Span or Clone."
						: L"A video file is missing. Choose an existing file for each display.";
					break;
				}
			}
			if (m_monitors.empty())
			{
				displayError = L"No displays are available for per-monitor video.";
			}
		}
		else
		{
			const DWORD attributes = settings.videoPath.empty()
				? INVALID_FILE_ATTRIBUTES
				: GetFileAttributesW(settings.videoPath.c_str());
			if (attributes == INVALID_FILE_ATTRIBUTES || (attributes & FILE_ATTRIBUTE_DIRECTORY) != 0)
			{
				videoError = settings.videoPath.empty()
					? L"Choose a video file. Browse to select an existing video."
					: L"Video file not found. Browse to choose an existing MP4, WMV, AVI, or MKV file.";
			}
		}
	}

	if (settings.useWebMode)
	{
		std::wstring resolvedPath;
		if (!WebWallpaperEngine::ResolvePackageDirectory(settings.webPackagePath, resolvedPath))
		{
			webError = settings.webPackagePath.empty()
				? L"Choose a Web package folder containing index.html."
				: L"Web package needs an index.html file. Choose the correct folder or add index.html.";
		}
	}

	return videoError.empty() && webError.empty() && displayError.empty();
}

bool SettingsWindow::UpdateValidation()
{
	AppSettings settings = m_pendingSettings;
	if (!ReadControls(settings))
	{
		SetWindowTextW(m_statusLabel, L"Could not read the settings. Try again.");
		return false;
	}

	std::wstring videoError;
	std::wstring webError;
	std::wstring displayError;
	const bool valid = ValidateSettings(settings, videoError, webError, displayError);
	SetWindowTextW(GetDlgItem(m_hwnd, IDC_VIDEO_ERROR), videoError.c_str());
	SetWindowTextW(GetDlgItem(m_hwnd, IDC_WEB_ERROR), webError.c_str());
	SetWindowTextW(GetDlgItem(m_hwnd, IDC_DISPLAY_ERROR), displayError.c_str());
	ShowWindow(
		GetDlgItem(m_hwnd, IDC_VIDEO_ERROR),
		m_activePage == Page::Wallpaper && !videoError.empty() ? SW_SHOW : SW_HIDE
	);
	ShowWindow(
		GetDlgItem(m_hwnd, IDC_WEB_ERROR),
		m_activePage == Page::Wallpaper && !webError.empty() ? SW_SHOW : SW_HIDE
	);
	ShowWindow(
		GetDlgItem(m_hwnd, IDC_DISPLAY_ERROR),
		m_activePage == Page::Display && !displayError.empty() ? SW_SHOW : SW_HIDE
	);
	return valid;
}

void SettingsWindow::UpdateDirtyState()
{
	AppSettings settings = m_pendingSettings;
	if (!ReadControls(settings))
	{
		return;
	}

	const bool valid = UpdateValidation();
	const bool startupEnabled = IsDlgButtonChecked(m_hwnd, IDC_STARTUP) == BST_CHECKED;
	m_dirty = !SettingsEqual(settings, m_initialSettings) || startupEnabled != m_initialStartupEnabled;
	if (!m_applyPending)
	{
		SetWindowTextW(
			m_statusLabel,
			!valid ? L"Fix the highlighted issue before applying." :
			m_dirty ? L"Unsaved changes" : L"Ready"
		);
	}
	EnableWindow(GetDlgItem(m_hwnd, IDC_APPLY), !m_applyPending && m_dirty && valid);
	EnableWindow(GetDlgItem(m_hwnd, IDC_SAVE), !m_applyPending && valid);
	EnableWindow(GetDlgItem(m_hwnd, IDC_CANCEL), !m_applyPending);
}

void SettingsWindow::CreateTooltips()
{
	m_tooltip = CreateWindowExW(
		WS_EX_TOPMOST,
		TOOLTIPS_CLASSW,
		nullptr,
		WS_POPUP | TTS_ALWAYSTIP | TTS_NOPREFIX,
		CW_USEDEFAULT,
		CW_USEDEFAULT,
		CW_USEDEFAULT,
		CW_USEDEFAULT,
		m_hwnd,
		nullptr,
		m_instance,
		nullptr
	);
	if (!m_tooltip)
	{
		LwLog(L"SettingsWindow: tooltip control creation failed error=%lu", GetLastError());
		return;
	}

	SetWindowPos(m_tooltip, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
	AddTooltip(m_videoPath, L"Select an existing MP4, WMV, AVI, or MKV video file.");
	AddTooltip(GetDlgItem(m_hwnd, IDC_BROWSE_VIDEO), L"Browse for a video wallpaper.");
	AddTooltip(GetDlgItem(m_hwnd, IDC_PREVIEW_VIDEO), L"Preview the selected video without saving settings.");
	AddTooltip(m_webPath, L"Select a local folder that contains index.html.");
	AddTooltip(GetDlgItem(m_hwnd, IDC_BROWSE_WEB), L"Browse for a Web package folder.");
	AddTooltip(m_displayMode, L"Span uses one canvas; Clone repeats the wallpaper; Per monitor allows separate videos.");
	AddTooltip(m_monitorList, L"Select a display before choosing its video wallpaper.");
	AddTooltip(GetDlgItem(m_hwnd, IDC_MONITOR_VIDEO), L"Choose a video for the selected display.");
	AddTooltip(GetDlgItem(m_hwnd, IDC_STARTUP), L"Start LiveWallpaperMVP when you sign in to Windows.");
	AddTooltip(GetDlgItem(m_hwnd, IDC_PAUSE_FULLSCREEN), L"Pause wallpaper playback while another app is fullscreen.");
	AddTooltip(GetDlgItem(m_hwnd, IDC_PAUSE_BATTERY), L"Pause wallpaper playback while running on battery.");
	AddTooltip(GetDlgItem(m_hwnd, IDC_MUTED), L"Mute audio from video wallpapers.");
	AddTooltip(GetDlgItem(m_hwnd, IDC_APPLY), L"Apply changes and keep this window open.");
	AddTooltip(GetDlgItem(m_hwnd, IDC_SAVE), L"Apply changes and close this window.");
	AddTooltip(GetDlgItem(m_hwnd, IDC_CANCEL), L"Discard unapplied changes and close this window.");
	AddTooltip(m_statusLabel, L"Shows whether settings are ready, changed, or being applied.");
}

void SettingsWindow::AddTooltip(HWND control, const wchar_t* text)
{
	if (!m_tooltip || !control)
	{
		return;
	}

	TOOLINFOW tool = {};
	tool.cbSize = sizeof(tool);
	tool.uFlags = TTF_IDISHWND | TTF_SUBCLASS;
	tool.hwnd = m_hwnd;
	tool.uId = reinterpret_cast<UINT_PTR>(control);
	tool.lpszText = const_cast<LPWSTR>(text);
	if (!SendMessageW(m_tooltip, TTM_ADDTOOLW, 0, reinterpret_cast<LPARAM>(&tool)))
	{
		LwLog(L"SettingsWindow: tooltip registration failed for control=%p", control);
	}
}

bool SettingsWindow::RestoreWindowPlacement()
{
	struct SavedPlacement
	{
		WINDOWPLACEMENT placement;
		UINT dpi;
	};

	HKEY key = nullptr;
	LSTATUS status = RegOpenKeyExW(
		HKEY_CURRENT_USER,
		L"Software\\LiveWallpaperMVP\\SettingsWindow",
		0,
		KEY_QUERY_VALUE,
		&key
	);
	if (status == ERROR_FILE_NOT_FOUND)
	{
		return false;
	}
	if (status != ERROR_SUCCESS)
	{
		LwLog(L"SettingsWindow: could not read saved placement registry key status=%ld", status);
		return false;
	}

	SavedPlacement saved = {};
	DWORD type = 0;
	DWORD size = sizeof(saved);
	status = RegQueryValueExW(
		key,
		L"Placement",
		nullptr,
		&type,
		reinterpret_cast<BYTE*>(&saved),
		&size
	);
	RegCloseKey(key);
	if (status != ERROR_SUCCESS || type != REG_BINARY || size != sizeof(saved) || saved.dpi == 0)
	{
		if (status != ERROR_FILE_NOT_FOUND)
		{
			LwLog(L"SettingsWindow: saved placement data is invalid status=%ld", status);
		}
		return false;
	}

	WINDOWPLACEMENT placement = saved.placement;
	placement.length = sizeof(placement);
	placement.rcNormalPosition.left = MulDiv(placement.rcNormalPosition.left, static_cast<int>(m_dpi), static_cast<int>(saved.dpi));
	placement.rcNormalPosition.top = MulDiv(placement.rcNormalPosition.top, static_cast<int>(m_dpi), static_cast<int>(saved.dpi));
	placement.rcNormalPosition.right = MulDiv(placement.rcNormalPosition.right, static_cast<int>(m_dpi), static_cast<int>(saved.dpi));
	placement.rcNormalPosition.bottom = MulDiv(placement.rcNormalPosition.bottom, static_cast<int>(m_dpi), static_cast<int>(saved.dpi));
	if (placement.showCmd == SW_SHOWMINIMIZED || placement.showCmd == SW_MINIMIZE)
	{
		placement.showCmd = SW_SHOWNORMAL;
	}
	if (!MonitorFromRect(&placement.rcNormalPosition, MONITOR_DEFAULTTONULL))
	{
		return false;
	}
	if (!SetWindowPlacement(m_hwnd, &placement))
	{
		LwLog(L"SettingsWindow: SetWindowPlacement failed error=%lu", GetLastError());
		return false;
	}
	return true;
}

void SettingsWindow::SaveWindowPlacement() const
{
	if (!m_hwnd || !IsWindowVisible(m_hwnd))
	{
		return;
	}

	WINDOWPLACEMENT placement = {};
	placement.length = sizeof(placement);
	if (!GetWindowPlacement(m_hwnd, &placement))
	{
		LwLog(L"SettingsWindow: GetWindowPlacement failed error=%lu", GetLastError());
		return;
	}

	struct SavedPlacement
	{
		WINDOWPLACEMENT placement;
		UINT dpi;
	} saved = { placement, m_dpi };

	HKEY key = nullptr;
	DWORD disposition = 0;
	LSTATUS status = RegCreateKeyExW(
		HKEY_CURRENT_USER,
		L"Software\\LiveWallpaperMVP\\SettingsWindow",
		0,
		nullptr,
		REG_OPTION_NON_VOLATILE,
		KEY_SET_VALUE,
		nullptr,
		&key,
		&disposition
	);
	UNREFERENCED_PARAMETER(disposition);
	if (status != ERROR_SUCCESS)
	{
		LwLog(L"SettingsWindow: could not save placement registry key status=%ld", status);
		return;
	}

	status = RegSetValueExW(
		key,
		L"Placement",
		0,
		REG_BINARY,
		reinterpret_cast<const BYTE*>(&saved),
		sizeof(saved)
	);
	RegCloseKey(key);
	if (status != ERROR_SUCCESS)
	{
		LwLog(L"SettingsWindow: could not save placement status=%ld", status);
	}
}

void SettingsWindow::PopulateControls(const AppSettings& settings)
{
	m_pendingSettings = settings;
	SetWindowTextW(m_videoPath, settings.videoPath.c_str());
	SetWindowTextW(m_webPath, settings.webPackagePath.c_str());
	CheckDlgButton(m_hwnd, IDC_MUTED, settings.muted ? BST_CHECKED : BST_UNCHECKED);
	CheckDlgButton(m_hwnd, IDC_PAUSE_FULLSCREEN, settings.pauseOnFullscreen ? BST_CHECKED : BST_UNCHECKED);
	CheckDlgButton(m_hwnd, IDC_PAUSE_BATTERY, settings.pauseOnBattery ? BST_CHECKED : BST_UNCHECKED);
	m_wallpaperMode = settings.useWebMode
		? WallpaperMode::Web
		: settings.useVideoMode ? WallpaperMode::Video : WallpaperMode::Ball;
	CheckDlgButton(m_hwnd, IDC_MODE_BALL, m_wallpaperMode == WallpaperMode::Ball ? BST_CHECKED : BST_UNCHECKED);
	CheckDlgButton(m_hwnd, IDC_VIDEO_MODE, m_wallpaperMode == WallpaperMode::Video ? BST_CHECKED : BST_UNCHECKED);
	CheckDlgButton(m_hwnd, IDC_WEB_MODE, m_wallpaperMode == WallpaperMode::Web ? BST_CHECKED : BST_UNCHECKED);
	InvalidateRect(GetDlgItem(m_hwnd, IDC_MODE_BALL), nullptr, TRUE);
	InvalidateRect(GetDlgItem(m_hwnd, IDC_VIDEO_MODE), nullptr, TRUE);
	InvalidateRect(GetDlgItem(m_hwnd, IDC_WEB_MODE), nullptr, TRUE);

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
	settings.useWebMode = m_wallpaperMode == WallpaperMode::Web;
	settings.useVideoMode = m_wallpaperMode == WallpaperMode::Video;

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
	std::wstring path;
	std::wstring error;
	if (!PickPath(m_hwnd, false, path, error))
	{
		if (!error.empty())
		{
			ShowError(error);
		}
		return;
	}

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
		m_monitorPaths[static_cast<size_t>(selected)] = path;
		UpdateMonitorRows();
		ListView_SetItemState(m_monitorList, selected, LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
	}
	else
	{
		SetWindowTextW(m_videoPath, path.c_str());
	}
	SetWallpaperMode(WallpaperMode::Video);
}

void SettingsWindow::BrowseWebPackage()
{
	std::wstring path;
	std::wstring error;
	if (!PickPath(m_hwnd, true, path, error))
	{
		if (!error.empty())
		{
			ShowError(error);
		}
		return;
	}

	SetWindowTextW(m_webPath, path.c_str());
	SetWallpaperMode(WallpaperMode::Web);
}

void SettingsWindow::ChooseMonitorVideo()
{
	const int selected = ListView_GetNextItem(m_monitorList, -1, LVNI_SELECTED);
	if (selected < 0 || static_cast<size_t>(selected) >= m_monitors.size())
	{
		ShowError(L"Select a display first.");
		return;
	}

	std::wstring path;
	std::wstring error;
	if (!PickPath(m_hwnd, false, path, error))
	{
		if (!error.empty())
		{
			ShowError(error);
		}
		return;
	}

	if (m_monitorPaths.size() < m_monitors.size())
	{
		m_monitorPaths.resize(m_monitors.size());
	}
	m_monitorPaths[static_cast<size_t>(selected)] = path;
	SetWallpaperMode(WallpaperMode::Video);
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
	SetWallpaperMode(WallpaperMode::Video);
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
	UpdateDirtyState();
}

void SettingsWindow::SaveAndClose()
{
	BeginApply(true);
}

void SettingsWindow::BeginApply(bool closeAfterApply)
{
	AppSettings settings = m_pendingSettings;
	if (!ReadControls(settings))
	{
		SetWindowTextW(m_statusLabel, L"Could not read the settings. Try again.");
		return;
	}

	std::wstring videoError;
	std::wstring webError;
	std::wstring displayError;
	if (!ValidateSettings(settings, videoError, webError, displayError))
	{
		UpdateDirtyState();
		if (!videoError.empty())
		{
			ShowPage(Page::Wallpaper);
			SetFocus(m_videoPath);
		}
		else if (!webError.empty())
		{
			ShowPage(Page::Wallpaper);
			SetFocus(m_webPath);
		}
		else
		{
			ShowPage(Page::Display);
			SetFocus(m_monitorList);
		}
		return;
	}

	const bool startupEnabled = IsDlgButtonChecked(m_hwnd, IDC_STARTUP) == BST_CHECKED;
	if (!m_dirty && !m_previewed)
	{
		if (closeAfterApply)
		{
			SaveWindowPlacement();
			DestroyWindow(m_hwnd);
		}
		else
		{
			SetWindowTextW(m_statusLabel, L"Applied");
		}
		return;
	}

	StartupManager startupManager;
	std::wstring error;
	if (startupEnabled != m_initialStartupEnabled && !startupManager.SetEnabled(startupEnabled, error))
	{
		UpdateDirtyState();
		SetWindowTextW(m_statusLabel, error.c_str());
		return;
	}

	m_applySettings = settings;
	m_pendingStartupEnabled = startupEnabled;
	m_startupBeforePending = m_initialStartupEnabled;
	m_startupChangedForPending = startupEnabled != m_initialStartupEnabled;
	m_closeAfterApply = closeAfterApply;
	m_applyPending = true;
	SetInputsEnabled(false);
	SetWindowTextW(m_statusLabel, L"Applying...");
	UpdateWindow(m_hwnd);
	if (!m_apply || !m_apply(settings, true, error))
	{
		if (m_startupChangedForPending)
		{
			std::wstring rollbackError;
			if (!startupManager.SetEnabled(m_startupBeforePending, rollbackError))
			{
				error += L"\nCould not restore the startup setting: " + rollbackError;
			}
		}
		m_applyPending = false;
		m_startupChangedForPending = false;
		SetInputsEnabled(true);
		UpdateDirtyState();
		SetWindowTextW(m_statusLabel, error.empty() ? L"Could not apply settings." : error.c_str());
		return;
	}
}

void SettingsWindow::CompleteApply(bool succeeded, const std::wstring& error)
{
	if (!m_applyPending)
	{
		return;
	}

	const bool closeAfterApply = m_closeAfterApply;
	m_applyPending = false;
	m_closeAfterApply = false;
	SetInputsEnabled(true);
	if (succeeded)
	{
		m_initialSettings = m_applySettings;
		m_pendingSettings = m_applySettings;
		m_monitorPaths = m_applySettings.perMonitorVideos;
		m_initialStartupEnabled = m_pendingStartupEnabled;
		m_startupChangedForPending = false;
		m_previewed = false;
		UpdateMonitorRows();
		UpdateDirtyState();
		SetWindowTextW(m_statusLabel, L"Applied");
		if (closeAfterApply && m_hwnd)
		{
			SaveWindowPlacement();
			DestroyWindow(m_hwnd);
		}
		return;
	}

	std::wstring displayedError = error.empty() ? L"Could not apply settings." : error;
	if (m_startupChangedForPending)
	{
		StartupManager startupManager;
		std::wstring rollbackError;
		if (!startupManager.SetEnabled(m_startupBeforePending, rollbackError))
		{
			displayedError += L"\nCould not restore the startup setting: " + rollbackError;
		}
		m_startupChangedForPending = false;
	}
	UpdateDirtyState();
	SetWindowTextW(m_statusLabel, L"Apply failed. See error details.");
	ShowError(displayedError);
}

void SettingsWindow::SetInputsEnabled(bool enabled)
{
	EnumChildWindows(
		m_hwnd,
		[](HWND control, LPARAM parameter) -> BOOL
		{
			const int id = GetDlgCtrlID(control);
			if (id == IDC_STATUS || id == IDC_MEMORY)
			{
				return TRUE;
			}
			wchar_t className[32] = {};
			GetClassNameW(control, className, static_cast<int>(_countof(className)));
			if (_wcsicmp(className, L"STATIC") != 0)
			{
				EnableWindow(control, parameter ? TRUE : FALSE);
			}
			return TRUE;
		},
		enabled ? 1 : 0
	);
}

void SettingsWindow::CancelAndClose()
{
	if (m_applyPending)
	{
		return;
	}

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
	SaveWindowPlacement();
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
	SetWindowTextW(m_pauseButton, L"Toggle wallpaper pause");
}

void SettingsWindow::ShowError(const std::wstring& message) const
{
	MessageBoxW(m_hwnd, message.c_str(), L"LiveWallpaperMVP", MB_OK | MB_ICONERROR);
}

LRESULT CALLBACK SettingsWindow::ControlSubclassProc(
	HWND hwnd,
	UINT message,
	WPARAM wParam,
	LPARAM lParam,
	UINT_PTR subclassId,
	DWORD_PTR referenceData)
{
	auto* self = reinterpret_cast<SettingsWindow*>(referenceData);
	if (message == WM_PAINT && self)
	{
		const int id = GetDlgCtrlID(hwnd);
		if (id == IDC_MODE_BALL || id == IDC_VIDEO_MODE || id == IDC_WEB_MODE)
		{
			PAINTSTRUCT paint = {};
			HDC dc = BeginPaint(hwnd, &paint);
			RECT client = {};
			GetClientRect(hwnd, &client);
			DRAWITEMSTRUCT drawItem = {};
			drawItem.CtlType = ODT_BUTTON;
			drawItem.CtlID = static_cast<UINT>(id);
			drawItem.hwndItem = hwnd;
			drawItem.hDC = dc;
			drawItem.rcItem = client;
			if (!IsWindowEnabled(hwnd))
			{
				drawItem.itemState |= ODS_DISABLED;
			}
			if (GetFocus() == hwnd)
			{
				drawItem.itemState |= ODS_FOCUS;
			}
			if ((SendMessageW(hwnd, BM_GETSTATE, 0, 0) & BST_PUSHED) != 0)
			{
				drawItem.itemState |= ODS_SELECTED;
			}
			self->DrawCustomButton(drawItem);
			EndPaint(hwnd, &paint);
			return 0;
		}
	}
	if (message == WM_KEYDOWN && self)
	{
		if (wParam == VK_TAB)
		{
			HWND next = GetNextDlgTabItem(self->m_hwnd, hwnd, (GetKeyState(VK_SHIFT) & 0x8000) != 0);
			for (int attempt = 0; next && next != hwnd && attempt < 128; ++attempt)
			{
				if (IsWindowVisible(next) && IsWindowEnabled(next))
				{
					SetFocus(next);
					return 0;
				}
				next = GetNextDlgTabItem(self->m_hwnd, next, (GetKeyState(VK_SHIFT) & 0x8000) != 0);
			}
		}
		else if (wParam == VK_ESCAPE)
		{
			self->CancelAndClose();
			return 0;
		}
		else if (wParam == VK_RETURN)
		{
			wchar_t className[32] = {};
			GetClassNameW(hwnd, className, static_cast<int>(_countof(className)));
			if (_wcsicmp(className, L"ComboBox") == 0 &&
				SendMessageW(hwnd, CB_GETDROPPEDSTATE, 0, 0) != FALSE)
			{
				return DefSubclassProc(hwnd, message, wParam, lParam);
			}
			self->SaveAndClose();
			return 0;
		}
	}
	else if (message == WM_SYSCHAR && self)
	{
		const wchar_t key = static_cast<wchar_t>(std::towupper(static_cast<wchar_t>(wParam)));
		switch (key)
		{
		case L'W':
			self->ShowPage(Page::Wallpaper);
			SetFocus(GetDlgItem(self->m_hwnd, IDC_NAV_WALLPAPER));
			return 0;
		case L'D':
			self->ShowPage(Page::Display);
			SetFocus(GetDlgItem(self->m_hwnd, IDC_NAV_DISPLAY));
			return 0;
		case L'F':
			self->ShowPage(Page::Performance);
			SetFocus(GetDlgItem(self->m_hwnd, IDC_NAV_PERFORMANCE));
			return 0;
		case L'G':
			self->ShowPage(Page::General);
			SetFocus(GetDlgItem(self->m_hwnd, IDC_NAV_GENERAL));
			return 0;
		case L'B':
			if (self->m_activePage == Page::Wallpaper)
			{
				if (self->m_wallpaperMode == WallpaperMode::Video)
				{
					self->BrowseVideoPath();
				}
				else if (self->m_wallpaperMode == WallpaperMode::Web)
				{
					self->BrowseWebPackage();
				}
				else
				{
					SetFocus(GetDlgItem(self->m_hwnd, IDC_MODE_BALL));
				}
				return 0;
			}
			break;
		case L'V':
			if (self->m_activePage == Page::Wallpaper)
			{
				self->SetWallpaperMode(WallpaperMode::Video);
				return 0;
			}
			break;
		case L'P':
			if (self->m_activePage == Page::Wallpaper)
			{
				self->SetWallpaperMode(WallpaperMode::Web);
				return 0;
			}
			break;
		case L'R':
			if (self->m_activePage == Page::Wallpaper &&
				self->m_wallpaperMode == WallpaperMode::Video)
			{
				self->PreviewVideo();
				return 0;
			}
			break;
		case L'A':
			self->BeginApply(false);
			return 0;
		case L'O':
			self->SaveAndClose();
			return 0;
		case L'C':
			self->CancelAndClose();
			return 0;
		default:
			break;
		}
	}
	else if (message == WM_NCDESTROY)
	{
		RemoveWindowSubclass(hwnd, ControlSubclassProc, subclassId);
	}
	return DefSubclassProc(hwnd, message, wParam, lParam);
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

	case WM_ERASEBKGND:
	{
		RECT client = {};
		GetClientRect(m_hwnd, &client);
		FillRect(reinterpret_cast<HDC>(wParam), &client, m_backgroundBrush);
		return 1;
	}

	case WM_PAINT:
	{
		PAINTSTRUCT paint = {};
		HDC dc = BeginPaint(m_hwnd, &paint);
		RECT client = {};
		GetClientRect(m_hwnd, &client);
		FillRect(dc, &client, m_backgroundBrush);

		RECT sidebar = client;
		sidebar.right = ScaleForDpi(216, m_dpi);
		FillRect(dc, &sidebar, m_sidebarBrush);
		HPEN dividerPen = CreatePen(PS_SOLID, 1, m_borderColor);
		if (dividerPen)
		{
			HGDIOBJ previousPen = SelectObject(dc, dividerPen);
			MoveToEx(dc, sidebar.right, 0, nullptr);
			LineTo(dc, sidebar.right, client.bottom);
			const int footerY = (std::max)(
				ScaleForDpi(560, m_dpi),
				static_cast<int>(client.bottom) - ScaleForDpi(60, m_dpi)
			);
			MoveToEx(dc, ScaleForDpi(240, m_dpi), footerY - ScaleForDpi(12, m_dpi), nullptr);
			LineTo(dc, client.right - ScaleForDpi(24, m_dpi), footerY - ScaleForDpi(12, m_dpi));
			SelectObject(dc, previousPen);
			DeleteObject(dividerPen);
		}

		HICON appIcon = LoadIconW(m_instance, MAKEINTRESOURCEW(IDI_APP_ICON));
		if (appIcon)
		{
			const int iconSize = ScaleForDpi(32, m_dpi);
			DrawIconEx(
				dc,
				ScaleForDpi(20, m_dpi),
				ScaleForDpi(24, m_dpi),
				appIcon,
				iconSize,
				iconSize,
				0,
				nullptr,
				DI_NORMAL
			);
		}
		EndPaint(m_hwnd, &paint);
		return 0;
	}

	case WM_DRAWITEM:
	{
		const auto* drawItem = reinterpret_cast<const DRAWITEMSTRUCT*>(lParam);
		if (drawItem && drawItem->CtlType == ODT_BUTTON)
		{
			DrawCustomButton(*drawItem);
			return TRUE;
		}
		break;
	}

	case WM_CTLCOLORSTATIC:
	{
		HDC dc = reinterpret_cast<HDC>(wParam);
		const HWND control = reinterpret_cast<HWND>(lParam);
		const int id = GetDlgCtrlID(control);
		COLORREF color = m_textColor;
		if (id == IDC_PAGE_DESCRIPTION || id == IDC_EMPTY_GUIDANCE ||
			id == IDC_DISPLAY_DESCRIPTION || id == IDC_MEMORY || id == 103)
		{
			color = m_mutedTextColor;
		}
		SetTextColor(dc, color);
		SetBkMode(dc, TRANSPARENT);
		return reinterpret_cast<LRESULT>(m_backgroundBrush);
	}

	case WM_CTLCOLORBTN:
	{
		HDC dc = reinterpret_cast<HDC>(wParam);
		SetTextColor(dc, m_textColor);
		SetBkMode(dc, TRANSPARENT);
		return reinterpret_cast<LRESULT>(m_backgroundBrush);
	}

	case WM_CTLCOLOREDIT:
	case WM_CTLCOLORLISTBOX:
	{
		HDC dc = reinterpret_cast<HDC>(wParam);
		SetTextColor(dc, m_textColor);
		SetBkColor(dc, m_surfaceColor);
		return reinterpret_cast<LRESULT>(m_surfaceBrush);
	}

	case WM_KEYDOWN:
		if (wParam == VK_RETURN)
		{
			SaveAndClose();
			return 0;
		}
		if (wParam == VK_ESCAPE)
		{
			CancelAndClose();
			return 0;
		}
		break;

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
				UpdateDirtyState();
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
				UpdateDirtyState();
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
				const WallpaperMode mode = LOWORD(wParam) == IDC_VIDEO_MODE
					? WallpaperMode::Video
					: LOWORD(wParam) == IDC_WEB_MODE ? WallpaperMode::Web : WallpaperMode::Ball;
				SetWallpaperMode(mode);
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
				UpdateDirtyState();
			}
			return 0;
		case IDC_STARTUP:
		case IDC_MUTED:
		case IDC_PAUSE_FULLSCREEN:
		case IDC_PAUSE_BATTERY:
			if (HIWORD(wParam) == BN_CLICKED)
			{
				UpdateDirtyState();
			}
			return 0;
		case IDC_TOGGLE_PAUSE:
		{
			const bool paused = m_togglePause ? m_togglePause() : false;
			SetWindowTextW(m_pauseButton, paused ? L"Resume wallpaper" : L"Pause wallpaper");
			return 0;
		}
		case IDC_RESET:
			if (MessageBoxW(
				m_hwnd,
				L"Reset wallpaper, display, performance, and startup options to their defaults? Changes will not be applied until you choose Apply or OK.",
				L"Reset to defaults",
				MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2
			) == IDYES)
			{
				m_monitorPaths.clear();
				PopulateControls(AppSettings{});
				CheckDlgButton(m_hwnd, IDC_STARTUP, BST_UNCHECKED);
				UpdateMonitorRows();
				UpdateDirtyState();
			}
			return 0;
		case IDC_APPLY: BeginApply(false); return 0;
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

	case WM_DROPFILES:
	{
		HDROP drop = reinterpret_cast<HDROP>(wParam);
		const UINT count = DragQueryFileW(drop, 0xFFFFFFFF, nullptr, 0);
		if (count != 1)
		{
			DragFinish(drop);
			SetWindowTextW(m_statusLabel, L"Drop one video file or Web package folder at a time.");
			return 0;
		}

		const UINT pathLength = DragQueryFileW(drop, 0, nullptr, 0);
		std::vector<wchar_t> pathBuffer(static_cast<size_t>(pathLength) + 1, L'\0');
		const UINT copied = DragQueryFileW(drop, 0, pathBuffer.data(), static_cast<UINT>(pathBuffer.size()));
		DragFinish(drop);
		if (copied == 0)
		{
			SetWindowTextW(m_statusLabel, L"Could not read the dropped path.");
			return 0;
		}

		const std::wstring path(pathBuffer.data());
		const DWORD attributes = GetFileAttributesW(path.c_str());
		if (attributes == INVALID_FILE_ATTRIBUTES)
		{
			SetWindowTextW(m_statusLabel, L"The dropped item could not be found.");
			return 0;
		}
		ShowPage(Page::Wallpaper);
		if ((attributes & FILE_ATTRIBUTE_DIRECTORY) != 0)
		{
			SetWindowTextW(m_webPath, path.c_str());
			SetWallpaperMode(WallpaperMode::Web);
		}
		else
		{
			const size_t dot = path.find_last_of(L'.');
			std::wstring extension = dot == std::wstring::npos ? L"" : path.substr(dot);
			std::transform(
				extension.begin(),
				extension.end(),
				extension.begin(),
				[](wchar_t character) { return static_cast<wchar_t>(std::towlower(character)); }
			);
			if (extension != L".mp4" && extension != L".wmv" && extension != L".avi" && extension != L".mkv")
			{
				SetWindowTextW(m_statusLabel, L"Drop an MP4, WMV, AVI, or MKV file, or a Web package folder.");
				return 0;
			}
			SetWindowTextW(m_videoPath, path.c_str());
			SetWallpaperMode(WallpaperMode::Video);
		}
		UpdateDirtyState();
		return 0;
	}

	case WM_CLOSE:
		CancelAndClose();
		return 0;

	case WM_NCDESTROY:
	{
		const HWND destroyedWindow = m_hwnd;
		SaveWindowPlacement();
		KillTimer(destroyedWindow, MEMORY_TIMER_ID);
		if (m_tooltip)
		{
			DestroyWindow(m_tooltip);
			m_tooltip = nullptr;
		}
		SetWindowLongPtrW(destroyedWindow, GWLP_USERDATA, 0);
		m_hwnd = nullptr;
		if (m_font)
		{
			DeleteObject(m_font);
			m_font = nullptr;
		}
		if (m_headingFont)
		{
			DeleteObject(m_headingFont);
			m_headingFont = nullptr;
		}
		if (m_backgroundBrush && m_backgroundBrush != GetSysColorBrush(COLOR_WINDOW))
		{
			DeleteObject(m_backgroundBrush);
			m_backgroundBrush = nullptr;
		}
		if (m_sidebarBrush && m_sidebarBrush != GetSysColorBrush(COLOR_3DFACE))
		{
			DeleteObject(m_sidebarBrush);
			m_sidebarBrush = nullptr;
		}
		if (m_surfaceBrush && m_surfaceBrush != GetSysColorBrush(COLOR_WINDOW))
		{
			DeleteObject(m_surfaceBrush);
			m_surfaceBrush = nullptr;
		}
		return DefWindowProcW(destroyedWindow, message, wParam, lParam);
	}
	}
	return DefWindowProcW(m_hwnd, message, wParam, lParam);
}
