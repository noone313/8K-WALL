#pragma once

#include "Settings.h"

#include <windows.h>

struct TrayMenuState
{
	bool videoMode = false;
	bool paused = false;
	DisplayMode displayMode = DisplayMode::Clone;
	bool muted = true;
	bool pauseOnFullscreen = true;
	bool pauseOnBattery = false;
};

enum TrayCommandId : UINT
{
	ID_TRAY_MODE_CIRCLE = 1001,
	ID_TRAY_MODE_VIDEO = 1002,
	ID_TRAY_CHOOSE_VIDEO = 1003,
	ID_TRAY_DISPLAY_SPAN = 1004,
	ID_TRAY_DISPLAY_CLONE = 1005,
	ID_TRAY_DISPLAY_PERMON = 1006,
	ID_TRAY_TOGGLE_MUTE = 1007,
	ID_TRAY_TOGGLE_PAUSE_FULLSCREEN = 1008,
	ID_TRAY_TOGGLE_PAUSE_BATTERY = 1009,
	ID_TRAY_RELOAD_SETTINGS = 1010,
	ID_TRAY_EXIT = 1011,
	ID_TRAY_OPEN_SETTINGS = 1012,
	ID_TRAY_TOGGLE_PAUSE = 1013,
	ID_TRAY_ABOUT = 1014
};

class TrayMenu
{
public:
	HMENU Create(const TrayMenuState& state) const;
};
