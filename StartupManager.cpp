#include "StartupManager.h"

#include <windows.h>

namespace
{
	constexpr wchar_t RUN_KEY[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
	constexpr wchar_t APP_VALUE[] = L"LiveWallpaperMVP";

	std::wstring FormatRegistryError(LSTATUS status)
	{
		wchar_t message[256] = {};
		_snwprintf_s(message, _countof(message), _TRUNCATE, L"Registry error %ld", status);
		return message;
	}

	std::wstring GetExecutableCommand()
	{
		wchar_t path[MAX_PATH] = {};
		const DWORD length = GetModuleFileNameW(nullptr, path, MAX_PATH);
		if (length == 0 || length >= MAX_PATH)
		{
			return {};
		}
		return L"\"" + std::wstring(path, length) + L"\"";
	}
}

bool StartupManager::GetEnabled(bool& enabled, std::wstring& error) const
{
	enabled = false;
	error.clear();

	HKEY key = nullptr;
	LSTATUS status = RegOpenKeyExW(HKEY_CURRENT_USER, RUN_KEY, 0, KEY_QUERY_VALUE, &key);
	if (status == ERROR_FILE_NOT_FOUND)
	{
		return true;
	}
	if (status != ERROR_SUCCESS)
	{
		error = FormatRegistryError(status);
		return false;
	}

	DWORD type = 0;
	DWORD bytes = 0;
	status = RegQueryValueExW(key, APP_VALUE, nullptr, &type, nullptr, &bytes);
	if (status == ERROR_FILE_NOT_FOUND)
	{
		RegCloseKey(key);
		return true;
	}
	if (status != ERROR_SUCCESS)
	{
		RegCloseKey(key);
		error = FormatRegistryError(status);
		return false;
	}

	enabled = type == REG_SZ && bytes >= sizeof(wchar_t);
	RegCloseKey(key);
	return true;
}

bool StartupManager::SetEnabled(bool enabled, std::wstring& error) const
{
	error.clear();
	HKEY key = nullptr;
	LSTATUS status = RegOpenKeyExW(HKEY_CURRENT_USER, RUN_KEY, 0, KEY_SET_VALUE, &key);
	if (status == ERROR_FILE_NOT_FOUND && enabled)
	{
		status = RegCreateKeyExW(
			HKEY_CURRENT_USER,
			RUN_KEY,
			0,
			nullptr,
			REG_OPTION_NON_VOLATILE,
			KEY_SET_VALUE,
			nullptr,
			&key,
			nullptr
		);
	}
	else if (status == ERROR_FILE_NOT_FOUND)
	{
		return true;
	}

	if (status != ERROR_SUCCESS)
	{
		error = FormatRegistryError(status);
		return false;
	}

	if (enabled)
	{
		const std::wstring command = GetExecutableCommand();
		if (command.empty())
		{
			RegCloseKey(key);
			error = L"Could not determine the application executable path.";
			return false;
		}
		status = RegSetValueExW(
			key,
			APP_VALUE,
			0,
			REG_SZ,
			reinterpret_cast<const BYTE*>(command.c_str()),
			static_cast<DWORD>((command.size() + 1) * sizeof(wchar_t))
		);
	}
	else
	{
		status = RegDeleteValueW(key, APP_VALUE);
		if (status == ERROR_FILE_NOT_FOUND)
		{
			status = ERROR_SUCCESS;
		}
	}

	RegCloseKey(key);
	if (status != ERROR_SUCCESS)
	{
		error = FormatRegistryError(status);
		return false;
	}
	return true;
}
