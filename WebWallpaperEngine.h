#pragma once

#include "WallpaperSource.h"

#include <windows.h>
#include <dcomp.h>

#include <memory>

class WebWallpaperEngine
{
public:
    WebWallpaperEngine() = default;
    ~WebWallpaperEngine();

    WebWallpaperEngine(const WebWallpaperEngine&) = delete;
    WebWallpaperEngine& operator=(const WebWallpaperEngine&) = delete;

    bool Initialize(
        IDCompositionDevice* dcompDevice,
        IDCompositionVisual* rootVisual,
        const WallpaperDefinition& wallpaper,
        const RECT& monitorBounds
    );
    static bool ResolvePackageDirectory(const std::wstring& requestedPath, std::wstring& resolvedPath);
    bool UpdateLayout(const RECT& monitorBounds);
    void Shutdown();

    bool IsReady() const;
    bool HasError() const;

private:
    struct State;
    std::shared_ptr<State> m_state;
};
