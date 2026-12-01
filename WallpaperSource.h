#pragma once

#include <cstdint>
#include <string>

enum class WallpaperType : std::uint8_t
{
    Video,
    Web
};

struct WallpaperDefinition
{
    WallpaperType type = WallpaperType::Video;
    std::wstring location; // Video file path or a local Web package directory containing index.html.
};
