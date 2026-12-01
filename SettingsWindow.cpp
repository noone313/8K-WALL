#include "SettingsWindow.h"

#include "StartupManager.h"
#include "resource.h"

#include <commdlg.h>
#include <dwmapi.h>
#include <psapi.h>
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
		WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX | WS_CLIPCHILDREN,
		CW_USEDEFAULT,
		CW_USEDEFAULT,
		ScaleForDpi(700, GetDpiForSystem()),
		ScaleForDpi(750, GetDpiForSystem()),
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
	AddControl(m_hwnd, L"BUTTON", L"Video", BS_GROUPBOX, 12, 10, 660, 82, 100);
	AddControl(m_hwnd, L"STATIC", L"Video file:", 0, 26, 42, 86, 22, 101);
	m_videoPath = AddControl(m_hwnd, L"EDIT", L"", WS_BORDER | ES_AUTOHSCROLL, 116, 39, 374, 25, IDC_VIDEO_PATH);
	AddControl(m_hwnd, L"BUTTON", L"Browse...", BS_PUSHBUTTON, 498, 39, 78, 25, IDC_BROWSE_VIDEO);
	AddControl(m_hwnd, L"BUTTON", L"Preview", BS_PUSHBUTTON, 582, 39, 78, 25, IDC_PREVIEW_VIDEO);

	AddControl(m_hwnd, L"BUTTON", L"Web Wallpaper", BS_GROUPBOX, 12, 100, 660, 75, 105);
	AddControl(m_hwnd, L"STATIC", L"Package folder:", 0, 26, 127, 86, 22, 104);
	m_webPath = AddControl(m_hwnd, L"EDIT", L"", WS_BORDER | ES_AUTOHSCROLL, 116, 122, 460, 25, IDC_WEB_PATH);
	AddControl(m_hwnd, L"BUTTON", L"Browse...", BS_PUSHBUTTON, 582, 122, 78, 25, IDC_BROWSE_WEB);

	AddControl(m_hwnd, L"BUTTON", L"Playback Options", BS_GROUPBOX, 12, 185, 660, 142, 106);
	AddControl(m_hwnd, L"BUTTON", L"Run at Windows startup", BS_AUTOCHECKBOX, 28, 209, 245, 24, IDC_STARTUP);
	AddControl(m_hwnd, L"BUTTON", L"Mute audio", BS_AUTOCHECKBOX, 322, 209, 220, 24, IDC_MUTED);
	AddControl(m_hwnd, L"BUTTON", L"Pause on fullscreen", BS_AUTOCHECKBOX, 28, 242, 275, 24, IDC_PAUSE_FULLSCREEN);
	AddControl(m_hwnd, L"BUTTON", L"Pause on battery", BS_AUTOCHECKBOX, 322, 242, 270, 24, IDC_PAUSE_BATTERY);
	AddControl(m_hwnd, L"BUTTON", L"Enable video playback", BS_AUTOCHECKBOX, 28, 275, 245, 24, IDC_VIDEO_MODE);
	AddControl(m_hwnd, L"BUTTON", L"Enable Web wallpaper", BS_AUTOCHECKBOX, 322, 275, 270, 24, IDC_WEB_MODE);

	AddControl(m_hwnd, L"BUTTON", L"Displays", BS_GROUPBOX, 12, 337, 660, 270, 107);
	AddControl(m_hwnd, L"STATIC", L"Display mode:", 0, 28, 361, 100, 22, 102);
	m_displayMode = AddControl(m_hwnd, L"COMBOBOX", L"", CBS_DROPDOWNLIST | WS_VSCROLL, 130, 357, 160, 100, IDC_DISPLAY_MODE);
	SendMessageW(m_displayMode, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"Span"));
	SendMessageW(m_displayMode, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"Clone"));
	SendMessageW(m_displayMode, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"PerMonitor"));

	m_monitorList = AddControl(
		m_hwnd,
		WC_LISTVIEWW,
		L"",
		LVS_REPORT | LVS_SINGLESEL | LVS_SHOWSELALWAYS | WS_BORDER,
		28,
		393,
		628,
		150,
		IDC_MONITOR_LIST
	);
	ListView_SetExtendedListViewStyle(m_monitorList, LVS_EX_FULLROWSELECT | LVS_EX_GRIDLINES);

	LVCOLUMNW column = {};
	column.mask = LVCF_TEXT | LVCF_WIDTH | LVCF_SUBITEM;
	column.pszText = const_cast<LPWSTR>(L"Display");
	column.cx = ScaleForDpi(270, m_dpi);
	ListView_InsertColumn(m_monitorList, 0, &column);
	column.pszText = const_cast<LPWSTR>(L"Resolution");
	column.cx = ScaleForDpi(120, m_dpi);
	ListView_InsertColumn(m_monitorList, 1, &column);
	column.pszText = const_cast<LPWSTR>(L"Video file");
	column.cx = ScaleForDpi(230, m_dpi);
	ListView_InsertColumn(m_monitorList, 2, &column);

	AddControl(m_hwnd, L"BUTTON", L"Choose video for selected display...", BS_PUSHBUTTON, 28, 552, 260, 28, IDC_MONITOR_VIDEO);
	m_memoryLabel = AddControl(m_hwnd, L"STATIC", L"Memory: -- MB", 0, 310, 557, 200, 22, IDC_MEMORY);
    wchar_t versionText[64] = {};
    if (LoadStringW(m_instance, IDS_APP_VERSION, versionText, static_cast<int>(_countof(versionText))) == 0)
    {
        wcscpy_s(versionText, L"Version 1.0");
    }
	AddControl(m_hwnd, L"STATIC", versionText, 0, 530, 557, 135, 22, 103);

	m_pauseButton = AddControl(m_hwnd, L"BUTTON", L"Pause wallpaper", BS_PUSHBUTTON, 28, 625, 200, 30, IDC_TOGGLE_PAUSE);
	AddControl(m_hwnd, L"BUTTON", L"Reset", BS_PUSHBUTTON, 325, 665, 90, 30, IDC_RESET);
	AddControl(m_hwnd, L"BUTTON", L"Save", BS_DEFPUSHBUTTON, 465, 665, 90, 30, IDC_SAVE);
	AddControl(m_hwnd, L"BUTTON", L"Cancel", BS_PUSHBUTTON, 565, 665, 90, 30, IDC_CANCEL);
	if (!m_videoPath || !m_webPath || !m_displayMode || !m_monitorList || !m_memoryLabel || !m_pauseButton)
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

	move(100, 12, 10, 660, 82);
	move(101, 26, 42, 86, 22);
	move(IDC_VIDEO_PATH, 116, 39, 374, 25);
	move(IDC_BROWSE_VIDEO, 498, 39, 78, 25);
	move(IDC_PREVIEW_VIDEO, 582, 39, 78, 25);
	move(105, 12, 100, 660, 75);
	move(104, 26, 127, 86, 22);
	move(IDC_WEB_PATH, 116, 122, 460, 25);
	move(IDC_BROWSE_WEB, 582, 122, 78, 25);
	move(106, 12, 185, 660, 142);
	move(IDC_STARTUP, 28, 209, 245, 24);
	move(IDC_MUTED, 322, 209, 220, 24);
	move(IDC_PAUSE_FULLSCREEN, 28, 242, 275, 24);
	move(IDC_PAUSE_BATTERY, 322, 242, 270, 24);
	move(IDC_VIDEO_MODE, 28, 275, 245, 24);
	move(IDC_WEB_MODE, 322, 275, 270, 24);
	move(107, 12, 337, 660, 270);
	move(102, 28, 361, 100, 22);
	move(IDC_DISPLAY_MODE, 130, 357, 160, 100);
	move(IDC_MONITOR_LIST, 28, 393, 628, 150);
	move(IDC_MONITOR_VIDEO, 28, 552, 260, 28);
	move(IDC_MEMORY, 310, 557, 200, 22);
	move(103, 530, 557, 135, 22);
	move(IDC_TOGGLE_PAUSE, 28, 625, 200, 30);
	move(IDC_RESET, 325, 665, 90, 30);
	move(IDC_SAVE, 465, 665, 90, 30);
	move(IDC_CANCEL, 565, 665, 90, 30);

	if (m_monitorList)
	{
		ListView_SetColumnWidth(m_monitorList, 0, ScaleForDpi(270, m_dpi));
		ListView_SetColumnWidth(m_monitorList, 1, ScaleForDpi(120, m_dpi));
		ListView_SetColumnWidth(m_monitorList, 2, ScaleForDpi(230, m_dpi));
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
	CheckDlgButton(m_hwnd, IDC_VIDEO_MODE, settings.useVideoMode && !settings.useWebMode ? BST_CHECKED : BST_UNCHECKED);
	CheckDlgButton(m_hwnd, IDC_WEB_MODE, settings.useWebMode ? BST_CHECKED : BST_UNCHECKED);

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
		case IDC_BROWSE_VIDEO: BrowseVideoPath(); return 0;
		case IDC_BROWSE_WEB: BrowseWebPackage(); return 0;
		case IDC_PREVIEW_VIDEO: PreviewVideo(); return 0;
		case IDC_MONITOR_VIDEO: ChooseMonitorVideo(); return 0;
		case IDC_VIDEO_MODE:
			m_pendingSettings.useVideoMode = IsDlgButtonChecked(m_hwnd, IDC_VIDEO_MODE) == BST_CHECKED;
			if (m_pendingSettings.useVideoMode)
			{
				m_pendingSettings.useWebMode = false;
				CheckDlgButton(m_hwnd, IDC_WEB_MODE, BST_UNCHECKED);
			}
			return 0;
		case IDC_WEB_MODE:
			m_pendingSettings.useWebMode = IsDlgButtonChecked(m_hwnd, IDC_WEB_MODE) == BST_CHECKED;
			if (m_pendingSettings.useWebMode)
			{
				m_pendingSettings.useVideoMode = false;
				CheckDlgButton(m_hwnd, IDC_VIDEO_MODE, BST_UNCHECKED);
			}
			return 0;
		case IDC_DISPLAY_MODE:
			if (HIWORD(wParam) == CBN_SELCHANGE && SendMessageW(m_displayMode, CB_GETCURSEL, 0, 0) == 2)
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
