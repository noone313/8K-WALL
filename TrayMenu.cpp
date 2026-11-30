#include "TrayMenu.h"

HMENU TrayMenu::Create(const TrayMenuState& state) const
{
	HMENU menu = CreatePopupMenu();
	if (!menu)
	{
		return nullptr;
	}

	AppendMenuW(menu, MF_STRING, ID_TRAY_OPEN_SETTINGS, L"Open settings...");
	AppendMenuW(menu, MF_STRING, ID_TRAY_TOGGLE_PAUSE, state.paused ? L"Resume wallpaper" : L"Pause wallpaper");
	AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
	AppendMenuW(
		menu,
		MF_STRING | (state.videoMode ? MF_UNCHECKED : MF_CHECKED),
		ID_TRAY_MODE_CIRCLE,
		L"Animated circle mode (default)"
	);
	AppendMenuW(
		menu,
		MF_STRING | (state.videoMode ? MF_CHECKED : MF_UNCHECKED),
		ID_TRAY_MODE_VIDEO,
		L"Video mode (MP4 / WMV)"
	);
	AppendMenuW(menu, MF_STRING, ID_TRAY_CHOOSE_VIDEO, L"Choose video file...");

	AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
	AppendMenuW(
		menu,
		MF_STRING | (state.displayMode == DisplayMode::Span ? MF_CHECKED : MF_UNCHECKED),
		ID_TRAY_DISPLAY_SPAN,
		L"Display mode: Span"
	);
	AppendMenuW(
		menu,
		MF_STRING | (state.displayMode == DisplayMode::Clone ? MF_CHECKED : MF_UNCHECKED),
		ID_TRAY_DISPLAY_CLONE,
		L"Display mode: Clone"
	);
	AppendMenuW(
		menu,
		MF_STRING | (state.displayMode == DisplayMode::PerMonitor ? MF_CHECKED : MF_UNCHECKED),
		ID_TRAY_DISPLAY_PERMON,
		L"Display mode: Per-Monitor"
	);

	AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
	AppendMenuW(menu, MF_STRING | (state.muted ? MF_CHECKED : MF_UNCHECKED), ID_TRAY_TOGGLE_MUTE, L"Mute audio");
	AppendMenuW(
		menu,
		MF_STRING | (state.pauseOnFullscreen ? MF_CHECKED : MF_UNCHECKED),
		ID_TRAY_TOGGLE_PAUSE_FULLSCREEN,
		L"Pause on fullscreen"
	);
	AppendMenuW(
		menu,
		MF_STRING | (state.pauseOnBattery ? MF_CHECKED : MF_UNCHECKED),
		ID_TRAY_TOGGLE_PAUSE_BATTERY,
		L"Pause on battery"
	);

	AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
	AppendMenuW(menu, MF_STRING, ID_TRAY_ABOUT, L"About");
	AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
	AppendMenuW(menu, MF_STRING, ID_TRAY_RELOAD_SETTINGS, L"Reload settings.json");
	AppendMenuW(menu, MF_STRING, ID_TRAY_EXIT, L"Exit (Ctrl+Alt+Q)");
	return menu;
}
