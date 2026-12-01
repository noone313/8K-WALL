#include "TrayMenu.h"

HMENU TrayMenu::Create(const TrayMenuState& state) const
{
	HMENU menu = CreatePopupMenu();
	if (!menu)
	{
		return nullptr;
	}

	AppendMenuW(menu, MF_STRING, ID_TRAY_OPEN_SETTINGS, L"Open Settings");
	AppendMenuW(
		menu,
		MF_STRING | (state.paused ? MF_CHECKED : MF_UNCHECKED),
		ID_TRAY_TOGGLE_PAUSE,
		state.paused ? L"Resume wallpaper" : L"Pause wallpaper"
	);
	AppendMenuW(
		menu,
		MF_STRING | (state.muted ? MF_CHECKED : MF_UNCHECKED),
		ID_TRAY_TOGGLE_MUTE,
		state.muted ? L"Unmute audio" : L"Mute audio"
	);
	AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
	AppendMenuW(menu, MF_STRING, ID_TRAY_EXIT, L"Exit");
	SetMenuDefaultItem(menu, ID_TRAY_OPEN_SETTINGS, FALSE);
	return menu;
}
