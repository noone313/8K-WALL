#include "WebWallpaperEngine.h"

#include "Log.h"

#include <WebView2.h>
#include <WebView2EnvironmentOptions.h>

#include <dcomp.h>
#include <shlobj.h>
#include <wrl.h>
#include <wrl/event.h>

#include <memory>
#include <string>
#include <vector>

namespace
{
    constexpr wchar_t kWallpaperHost[] = L"wallpaper.local";
    constexpr wchar_t kWallpaperOrigin[] = L"https://wallpaper.local/";
    constexpr wchar_t kHostWindowClass[] = L"LiveWallpaperWebHostWindowClass";

    LRESULT CALLBACK WebHostWindowProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam)
    {
        UNREFERENCED_PARAMETER(wParam);
        UNREFERENCED_PARAMETER(lParam);

        if (message == WM_NCHITTEST)
        {
            return HTTRANSPARENT;
        }
        if (message == WM_MOUSEACTIVATE)
        {
            return MA_NOACTIVATE;
        }
        if (message == WM_ERASEBKGND)
        {
            return 1;
        }
        return DefWindowProcW(hwnd, message, wParam, lParam);
    }

    void GetOffscreenHostPosition(int width, int height, int& x, int& y)
    {
        x = GetSystemMetrics(SM_XVIRTUALSCREEN) - width - 64;
        y = GetSystemMetrics(SM_YVIRTUALSCREEN) - height - 64;
    }

    bool PositionOffscreenHost(HWND host, int width, int height)
    {
        int x = 0;
        int y = 0;
        GetOffscreenHostPosition(width, height, x, y);
        return SetWindowPos(
            host,
            HWND_TOP,
            x,
            y,
            width,
            height,
            SWP_NOACTIVATE | SWP_SHOWWINDOW
        ) != FALSE;
    }

    HWND CreateWebHostWindow(int width, int height)
    {
        WNDCLASSEXW windowClass = {};
        windowClass.cbSize = sizeof(windowClass);
        windowClass.style = CS_HREDRAW | CS_VREDRAW;
        windowClass.lpfnWndProc = WebHostWindowProc;
        windowClass.hInstance = GetModuleHandleW(nullptr);
        windowClass.lpszClassName = kHostWindowClass;

        if (!RegisterClassExW(&windowClass) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS)
        {
            LwLog(L"WebWallpaperEngine: RegisterClassExW failed error=%lu", GetLastError());
            return nullptr;
        }

        int x = 0;
        int y = 0;
        GetOffscreenHostPosition(width, height, x, y);

        HWND host = CreateWindowExW(
            WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE,
            kHostWindowClass,
            L"LiveWallpaperWebHost",
            WS_POPUP,
            x,
            y,
            width,
            height,
            nullptr,
            nullptr,
            windowClass.hInstance,
            nullptr
        );
        if (!host)
        {
            const DWORD createError = GetLastError();
            LwLog(L"WebWallpaperEngine: CreateWindowExW(offscreen host) failed error=%lu", createError);
            return nullptr;
        }

        if (!PositionOffscreenHost(host, width, height))
        {
            LwLog(L"WebWallpaperEngine: positioning offscreen host failed error=%lu", GetLastError());
            DestroyWindow(host);
            return nullptr;
        }
        return host;
    }

    bool CheckWebViewResult(HRESULT hr, const wchar_t* operation)
    {
        if (FAILED(hr))
        {
            LwLog(L"WebWallpaperEngine: %s failed hr=0x%08lX", operation, static_cast<unsigned long>(hr));
            return false;
        }
        return true;
    }

    bool IsPackageUrl(const wchar_t* uri)
    {
        if (!uri)
        {
            return false;
        }
        return _wcsnicmp(uri, kWallpaperOrigin, _countof(kWallpaperOrigin) - 1) == 0;
    }

    bool ResolveLocalPackageDirectory(const std::wstring& requestedPath, std::wstring& resolvedPath)
    {
        if (requestedPath.empty() || requestedPath.rfind(L"\\\\", 0) == 0)
        {
            return false;
        }

        const DWORD required = GetFullPathNameW(requestedPath.c_str(), 0, nullptr, nullptr);
        if (required == 0)
        {
            LwLog(L"WebWallpaperEngine: GetFullPathNameW failed error=%lu", GetLastError());
            return false;
        }

        std::vector<wchar_t> pathBuffer(required);
        const DWORD length = GetFullPathNameW(
            requestedPath.c_str(),
            static_cast<DWORD>(pathBuffer.size()),
            pathBuffer.data(),
            nullptr
        );
        if (length == 0 || length >= pathBuffer.size())
        {
            LwLog(L"WebWallpaperEngine: could not resolve package path error=%lu", GetLastError());
            return false;
        }

        resolvedPath.assign(pathBuffer.data(), length);
        if (resolvedPath.size() < 3 || resolvedPath[1] != L':')
        {
            return false;
        }

        const std::wstring driveRoot = resolvedPath.substr(0, 3);
        const UINT driveType = GetDriveTypeW(driveRoot.c_str());
        if (driveType != DRIVE_FIXED && driveType != DRIVE_REMOVABLE)
        {
            LwLog(L"WebWallpaperEngine: package must be on a local drive path=%s", resolvedPath.c_str());
            return false;
        }

        const DWORD directoryAttributes = GetFileAttributesW(resolvedPath.c_str());
        if (directoryAttributes == INVALID_FILE_ATTRIBUTES ||
            (directoryAttributes & FILE_ATTRIBUTE_DIRECTORY) == 0)
        {
            LwLog(L"WebWallpaperEngine: package directory does not exist path=%s", resolvedPath.c_str());
            return false;
        }

        std::wstring entryPath = resolvedPath;
        if (entryPath.back() != L'\\')
        {
            entryPath.push_back(L'\\');
        }
        entryPath += L"index.html";

        const DWORD entryAttributes = GetFileAttributesW(entryPath.c_str());
        if (entryAttributes == INVALID_FILE_ATTRIBUTES ||
            (entryAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0)
        {
            LwLog(L"WebWallpaperEngine: package entry index.html is missing path=%s", entryPath.c_str());
            return false;
        }

        return true;
    }

    bool CreateProfileDirectory(std::wstring& profilePath)
    {
        PWSTR localAppData = nullptr;
        HRESULT hr = SHGetKnownFolderPath(FOLDERID_LocalAppData, KF_FLAG_CREATE, nullptr, &localAppData);
        if (FAILED(hr))
        {
            LwLog(L"WebWallpaperEngine: SHGetKnownFolderPath failed hr=0x%08lX", static_cast<unsigned long>(hr));
            return false;
        }

        GUID profileId = {};
        hr = CoCreateGuid(&profileId);
        if (FAILED(hr))
        {
            CoTaskMemFree(localAppData);
            LwLog(L"WebWallpaperEngine: CoCreateGuid failed hr=0x%08lX", static_cast<unsigned long>(hr));
            return false;
        }

        wchar_t profileName[40] = {};
        if (StringFromGUID2(profileId, profileName, static_cast<int>(_countof(profileName))) == 0)
        {
            CoTaskMemFree(localAppData);
            LwLog(L"WebWallpaperEngine: StringFromGUID2 failed");
            return false;
        }

        profilePath = localAppData;
        CoTaskMemFree(localAppData);
        profilePath += L"\\LiveWallpaperMVP\\WebView2Profiles\\";
        profilePath += profileName;

        const int createResult = SHCreateDirectoryExW(nullptr, profilePath.c_str(), nullptr);
        if (createResult != ERROR_SUCCESS && createResult != ERROR_ALREADY_EXISTS)
        {
            LwLog(L"WebWallpaperEngine: could not create isolated profile directory error=%d", createResult);
            return false;
        }
        return true;
    }
}

bool WebWallpaperEngine::ResolvePackageDirectory(
    const std::wstring& requestedPath,
    std::wstring& resolvedPath)
{
    return ResolveLocalPackageDirectory(requestedPath, resolvedPath);
}

struct WebWallpaperEngine::State : std::enable_shared_from_this<State>
{
    HWND host = nullptr;
    DWORD threadId = 0;
    int width = 0;
    int height = 0;
    bool ready = false;
    bool failed = false;
    bool cancelled = false;
    bool blockedResourceLogged = false;
    std::wstring packagePath;
    std::wstring profilePath;

    Microsoft::WRL::ComPtr<ICoreWebView2Environment> environment;
    Microsoft::WRL::ComPtr<ICoreWebView2> webView;
    Microsoft::WRL::ComPtr<ICoreWebView2Controller> controller;
    Microsoft::WRL::ComPtr<ICoreWebView2CompositionController> compositionController;
    Microsoft::WRL::ComPtr<ICoreWebView2_4> webView4;
    Microsoft::WRL::ComPtr<IDCompositionDevice> dcompDevice;
    Microsoft::WRL::ComPtr<IDCompositionVisual> dcompRootVisual;
    Microsoft::WRL::ComPtr<IDCompositionVisual> dcompVisual;
    bool dcompVisualAttached = false;

    EventRegistrationToken navigationToken = {};
    EventRegistrationToken frameNavigationToken = {};
    EventRegistrationToken resourceToken = {};
    EventRegistrationToken newWindowToken = {};
    EventRegistrationToken permissionToken = {};
    EventRegistrationToken downloadToken = {};
    EventRegistrationToken navigationCompletedToken = {};
    bool hasNavigationToken = false;
    bool hasFrameNavigationToken = false;
    bool hasResourceToken = false;
    bool hasNewWindowToken = false;
    bool hasPermissionToken = false;
    bool hasDownloadToken = false;
    bool hasNavigationCompletedToken = false;

    bool InitializeComposition(
        IDCompositionDevice* sharedDevice,
        IDCompositionVisual* rootVisual)
    {
        if (!sharedDevice || !rootVisual)
        {
            LwLog(L"WebWallpaperEngine: missing shared DirectComposition device or root visual");
            return false;
        }

        dcompDevice = sharedDevice;
        dcompRootVisual = rootVisual;
        HRESULT hr = dcompDevice->CreateVisual(&dcompVisual);
        if (!CheckWebViewResult(hr, L"CreateVisual for WebView2"))
        {
            return false;
        }
        hr = dcompRootVisual->AddVisual(dcompVisual.Get(), TRUE, nullptr);
        if (!CheckWebViewResult(hr, L"AddVisual for WebView2"))
        {
            return false;
        }
        dcompVisualAttached = true;
        hr = dcompDevice->Commit();
        return CheckWebViewResult(hr, L"Commit WebView2 visual attachment");
    }

    void Fail(const wchar_t* operation, HRESULT hr)
    {
        failed = true;
        ready = false;
        LwLog(L"WebWallpaperEngine: %s failed hr=0x%08lX", operation, static_cast<unsigned long>(hr));
    }

    bool ConfigureWebView()
    {
        HRESULT hr = controller->get_CoreWebView2(&webView);
        if (!CheckWebViewResult(hr, L"get_CoreWebView2"))
        {
            return false;
        }

        Microsoft::WRL::ComPtr<ICoreWebView2Settings> settings;
        hr = webView->get_Settings(&settings);
        if (!CheckWebViewResult(hr, L"get_Settings"))
        {
            return false;
        }

        const HRESULT settingsResults[] = {
            settings->put_IsScriptEnabled(TRUE),
            settings->put_IsWebMessageEnabled(FALSE),
            settings->put_AreDefaultScriptDialogsEnabled(FALSE),
            settings->put_IsStatusBarEnabled(FALSE),
            settings->put_AreDevToolsEnabled(FALSE),
            settings->put_AreDefaultContextMenusEnabled(FALSE),
            settings->put_AreHostObjectsAllowed(FALSE),
            settings->put_IsZoomControlEnabled(FALSE)
        };
        for (HRESULT settingsResult : settingsResults)
        {
            if (FAILED(settingsResult))
            {
                Fail(L"security settings", settingsResult);
                return false;
            }
        }

        Microsoft::WRL::ComPtr<ICoreWebView2_3> webView3;
        hr = webView.As(&webView3);
        if (!CheckWebViewResult(hr, L"QueryInterface ICoreWebView2_3"))
        {
            return false;
        }
        hr = webView3->SetVirtualHostNameToFolderMapping(
            kWallpaperHost,
            packagePath.c_str(),
            COREWEBVIEW2_HOST_RESOURCE_ACCESS_KIND_DENY_CORS
        );
        if (!CheckWebViewResult(hr, L"SetVirtualHostNameToFolderMapping"))
        {
            return false;
        }

        hr = webView->AddWebResourceRequestedFilter(
            L"https://*/*",
            COREWEBVIEW2_WEB_RESOURCE_CONTEXT_ALL
        );
        if (SUCCEEDED(hr))
        {
            hr = webView->AddWebResourceRequestedFilter(
                L"http://*/*",
                COREWEBVIEW2_WEB_RESOURCE_CONTEXT_ALL
            );
        }
        if (SUCCEEDED(hr))
        {
            hr = webView->AddWebResourceRequestedFilter(
                L"wss://*/*",
                COREWEBVIEW2_WEB_RESOURCE_CONTEXT_ALL
            );
        }
        if (SUCCEEDED(hr))
        {
            hr = webView->AddWebResourceRequestedFilter(
                L"ws://*/*",
                COREWEBVIEW2_WEB_RESOURCE_CONTEXT_ALL
            );
        }
        if (!CheckWebViewResult(hr, L"AddWebResourceRequestedFilter"))
        {
            return false;
        }

        std::weak_ptr<State> weakState = shared_from_this();
        hr = webView->add_NavigationStarting(
            Microsoft::WRL::Callback<ICoreWebView2NavigationStartingEventHandler>(
                [weakState](ICoreWebView2*, ICoreWebView2NavigationStartingEventArgs* args) -> HRESULT
                {
                    std::shared_ptr<State> state = weakState.lock();
                    if (!state || state->cancelled)
                    {
                        return S_OK;
                    }

                    LPWSTR rawUri = nullptr;
                    HRESULT eventHr = args->get_Uri(&rawUri);
                    if (FAILED(eventHr))
                    {
                        state->Fail(L"NavigationStarting::get_Uri", eventHr);
                        return S_OK;
                    }

                    const std::wstring requestedUri = rawUri ? rawUri : L"";
                    const bool allowed = IsPackageUrl(rawUri);
                    CoTaskMemFree(rawUri);
                    if (!allowed)
                    {
                        LwLog(L"WebWallpaperEngine: blocked navigation uri=%s", requestedUri.c_str());
                        eventHr = args->put_Cancel(TRUE);
                        if (FAILED(eventHr))
                        {
                            state->Fail(L"NavigationStarting::put_Cancel", eventHr);
                        }
                    }
                    return S_OK;
                }).Get(),
            &navigationToken
        );
        if (!CheckWebViewResult(hr, L"add_NavigationStarting"))
        {
            return false;
        }
        hasNavigationToken = true;

        hr = webView->add_FrameNavigationStarting(
            Microsoft::WRL::Callback<ICoreWebView2NavigationStartingEventHandler>(
                [weakState](ICoreWebView2*, ICoreWebView2NavigationStartingEventArgs* args) -> HRESULT
                {
                    std::shared_ptr<State> state = weakState.lock();
                    if (!state || state->cancelled)
                    {
                        return S_OK;
                    }

                    LPWSTR rawUri = nullptr;
                    HRESULT eventHr = args->get_Uri(&rawUri);
                    if (FAILED(eventHr))
                    {
                        state->Fail(L"FrameNavigationStarting::get_Uri", eventHr);
                        return S_OK;
                    }

                    const std::wstring requestedUri = rawUri ? rawUri : L"";
                    const bool allowed = IsPackageUrl(rawUri);
                    CoTaskMemFree(rawUri);
                    if (!allowed)
                    {
                        LwLog(L"WebWallpaperEngine: blocked frame navigation uri=%s", requestedUri.c_str());
                        eventHr = args->put_Cancel(TRUE);
                        if (FAILED(eventHr))
                        {
                            state->Fail(L"FrameNavigationStarting::put_Cancel", eventHr);
                        }
                    }
                    return S_OK;
                }).Get(),
            &frameNavigationToken
        );
        if (!CheckWebViewResult(hr, L"add_FrameNavigationStarting"))
        {
            return false;
        }
        hasFrameNavigationToken = true;

        hr = webView->add_WebResourceRequested(
            Microsoft::WRL::Callback<ICoreWebView2WebResourceRequestedEventHandler>(
                [weakState](ICoreWebView2*, ICoreWebView2WebResourceRequestedEventArgs* args) -> HRESULT
                {
                    std::shared_ptr<State> state = weakState.lock();
                    if (!state || state->cancelled)
                    {
                        return S_OK;
                    }

                    Microsoft::WRL::ComPtr<ICoreWebView2WebResourceRequest> request;
                    HRESULT eventHr = args->get_Request(&request);
                    LPWSTR rawUri = nullptr;
                    if (SUCCEEDED(eventHr))
                    {
                        eventHr = request->get_Uri(&rawUri);
                    }
                    if (FAILED(eventHr))
                    {
                        state->Fail(L"WebResourceRequested::get_Uri", eventHr);
                        return S_OK;
                    }

                    const std::wstring requestUri = rawUri ? rawUri : L"";
                    const bool allowed = IsPackageUrl(rawUri);
                    CoTaskMemFree(rawUri);
                    if (allowed)
                    {
                        return S_OK;
                    }

                    Microsoft::WRL::ComPtr<ICoreWebView2WebResourceResponse> response;
                    eventHr = state->environment->CreateWebResourceResponse(
                        nullptr,
                        403,
                        L"Blocked by wallpaper sandbox",
                        L"Content-Type: text/plain",
                        &response
                    );
                    if (SUCCEEDED(eventHr))
                    {
                        eventHr = args->put_Response(response.Get());
                    }
                    if (FAILED(eventHr))
                    {
                        state->Fail(L"block external web resource", eventHr);
                    }
                    else if (!state->blockedResourceLogged)
                    {
                        state->blockedResourceLogged = true;
                        LwLog(L"WebWallpaperEngine: blocked external resource uri=%s", requestUri.c_str());
                    }
                    return S_OK;
                }).Get(),
            &resourceToken
        );
        if (!CheckWebViewResult(hr, L"add_WebResourceRequested"))
        {
            return false;
        }
        hasResourceToken = true;

        hr = webView->add_NewWindowRequested(
            Microsoft::WRL::Callback<ICoreWebView2NewWindowRequestedEventHandler>(
                [weakState](ICoreWebView2*, ICoreWebView2NewWindowRequestedEventArgs* args) -> HRESULT
                {
                    std::shared_ptr<State> state = weakState.lock();
                    if (!state || state->cancelled)
                    {
                        return S_OK;
                    }
                    const HRESULT eventHr = args->put_Handled(TRUE);
                    if (FAILED(eventHr))
                    {
                        state->Fail(L"NewWindowRequested::put_Handled", eventHr);
                    }
                    return S_OK;
                }).Get(),
            &newWindowToken
        );
        if (!CheckWebViewResult(hr, L"add_NewWindowRequested"))
        {
            return false;
        }
        hasNewWindowToken = true;

        hr = webView->add_PermissionRequested(
            Microsoft::WRL::Callback<ICoreWebView2PermissionRequestedEventHandler>(
                [weakState](ICoreWebView2*, ICoreWebView2PermissionRequestedEventArgs* args) -> HRESULT
                {
                    std::shared_ptr<State> state = weakState.lock();
                    if (!state || state->cancelled)
                    {
                        return S_OK;
                    }
                    const HRESULT eventHr = args->put_State(COREWEBVIEW2_PERMISSION_STATE_DENY);
                    if (FAILED(eventHr))
                    {
                        state->Fail(L"PermissionRequested", eventHr);
                    }
                    return S_OK;
                }).Get(),
            &permissionToken
        );
        if (!CheckWebViewResult(hr, L"add_PermissionRequested"))
        {
            return false;
        }
        hasPermissionToken = true;

        hr = webView.As(&webView4);
        if (!CheckWebViewResult(hr, L"QueryInterface ICoreWebView2_4"))
        {
            return false;
        }
        hr = webView4->add_DownloadStarting(
            Microsoft::WRL::Callback<ICoreWebView2DownloadStartingEventHandler>(
                [weakState](ICoreWebView2*, ICoreWebView2DownloadStartingEventArgs* args) -> HRESULT
                {
                    std::shared_ptr<State> state = weakState.lock();
                    if (!state || state->cancelled)
                    {
                        return S_OK;
                    }
                    const HRESULT eventHr = args->put_Cancel(TRUE);
                    if (FAILED(eventHr))
                    {
                        state->Fail(L"DownloadStarting::put_Cancel", eventHr);
                    }
                    return S_OK;
                }).Get(),
            &downloadToken
        );
        if (!CheckWebViewResult(hr, L"add_DownloadStarting"))
        {
            return false;
        }
        hasDownloadToken = true;

        hr = webView->add_NavigationCompleted(
            Microsoft::WRL::Callback<ICoreWebView2NavigationCompletedEventHandler>(
                [weakState](ICoreWebView2*, ICoreWebView2NavigationCompletedEventArgs* args) -> HRESULT
                {
                    std::shared_ptr<State> state = weakState.lock();
                    if (!state || state->cancelled)
                    {
                        return S_OK;
                    }

                    BOOL succeeded = FALSE;
                    HRESULT eventHr = args->get_IsSuccess(&succeeded);
                    if (FAILED(eventHr))
                    {
                        state->Fail(L"NavigationCompleted::get_IsSuccess", eventHr);
                    }
                    else
                    {
                        state->ready = succeeded != FALSE;
                        if (!state->ready)
                        {
                            state->failed = true;
                            COREWEBVIEW2_WEB_ERROR_STATUS errorStatus = COREWEBVIEW2_WEB_ERROR_STATUS_UNKNOWN;
                            if (SUCCEEDED(args->get_WebErrorStatus(&errorStatus)))
                            {
                                LwLog(L"WebWallpaperEngine: package navigation failed status=%u", static_cast<unsigned>(errorStatus));
                            }
                        }
                    }
                    return S_OK;
                }).Get(),
            &navigationCompletedToken
        );
        if (!CheckWebViewResult(hr, L"add_NavigationCompleted"))
        {
            return false;
        }
        hasNavigationCompletedToken = true;

        RECT bounds = { 0, 0, width, height };
        hr = controller->put_Bounds(bounds);
        if (!CheckWebViewResult(hr, L"controller::put_Bounds"))
        {
            return false;
        }

        Microsoft::WRL::ComPtr<ICoreWebView2Controller3> controller3;
        if (SUCCEEDED(controller.As(&controller3)))
        {
            const UINT dpi = GetDpiForWindow(host);
            if (dpi != 0)
            {
                hr = controller3->put_RasterizationScale(static_cast<double>(dpi) / 96.0);
                if (!CheckWebViewResult(hr, L"controller::put_RasterizationScale"))
                {
                    return false;
                }
            }
        }

        hr = controller->put_IsVisible(TRUE);
        if (!CheckWebViewResult(hr, L"controller::put_IsVisible"))
        {
            return false;
        }

        const std::wstring startUrl = std::wstring(kWallpaperOrigin) + L"index.html";
        hr = webView->Navigate(startUrl.c_str());
        if (!CheckWebViewResult(hr, L"Navigate package entry"))
        {
            return false;
        }

        LwLog(L"WebWallpaperEngine: sandboxed local package started host=%p", host);
        return true;
    }

    HRESULT Start()
    {
        Microsoft::WRL::ComPtr<CoreWebView2EnvironmentOptions> concreteOptions =
            Microsoft::WRL::Make<CoreWebView2EnvironmentOptions>();
        if (!concreteOptions)
        {
            return E_OUTOFMEMORY;
        }

        Microsoft::WRL::ComPtr<ICoreWebView2EnvironmentOptions2> options2;
        HRESULT hr = concreteOptions.As(&options2);
        if (FAILED(hr))
        {
            return hr;
        }
        hr = options2->put_ExclusiveUserDataFolderAccess(TRUE);
        if (FAILED(hr))
        {
            return hr;
        }

        Microsoft::WRL::ComPtr<ICoreWebView2EnvironmentOptions> options;
        hr = concreteOptions.As(&options);
        if (FAILED(hr))
        {
            return hr;
        }

        std::weak_ptr<State> weakState = shared_from_this();
        return CreateCoreWebView2EnvironmentWithOptions(
            nullptr,
            profilePath.c_str(),
            options.Get(),
            Microsoft::WRL::Callback<ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler>(
                [weakState](HRESULT result, ICoreWebView2Environment* createdEnvironment) -> HRESULT
                {
                    std::shared_ptr<State> state = weakState.lock();
                    if (!state || state->cancelled)
                    {
                        return S_OK;
                    }
                    if (FAILED(result) || !createdEnvironment)
                    {
                        state->Fail(L"CreateCoreWebView2EnvironmentWithOptions callback", FAILED(result) ? result : E_FAIL);
                        return S_OK;
                    }

                    state->environment = createdEnvironment;
                    Microsoft::WRL::ComPtr<ICoreWebView2Environment3> environment3;
                    HRESULT callbackHr = state->environment.As(&environment3);
                    if (FAILED(callbackHr))
                    {
                        state->Fail(L"QueryInterface ICoreWebView2Environment3", callbackHr);
                        return S_OK;
                    }

                    callbackHr = environment3->CreateCoreWebView2CompositionController(
                        state->host,
                        Microsoft::WRL::Callback<ICoreWebView2CreateCoreWebView2CompositionControllerCompletedHandler>(
                            [weakState](HRESULT controllerResult, ICoreWebView2CompositionController* createdController) -> HRESULT
                            {
                                std::shared_ptr<State> controllerState = weakState.lock();
                                if (!controllerState || controllerState->cancelled)
                                {
                                    return S_OK;
                                }
                                if (FAILED(controllerResult) || !createdController)
                                {
                                    controllerState->Fail(
                                        L"CreateCoreWebView2CompositionController callback",
                                        FAILED(controllerResult) ? controllerResult : E_FAIL
                                    );
                                    return S_OK;
                                }

                                controllerState->compositionController = createdController;
                                HRESULT callbackResult = createdController->put_RootVisualTarget(
                                    controllerState->dcompVisual.Get()
                                );
                                if (FAILED(callbackResult))
                                {
                                    controllerState->Fail(L"compositionController::put_RootVisualTarget", callbackResult);
                                    return S_OK;
                                }
                                callbackResult = controllerState->dcompDevice->Commit();
                                if (FAILED(callbackResult))
                                {
                                    controllerState->Fail(L"DirectComposition Commit after WebView attach", callbackResult);
                                    return S_OK;
                                }
                                callbackResult = createdController->QueryInterface(
                                    IID_PPV_ARGS(&controllerState->controller)
                                );
                                if (FAILED(callbackResult))
                                {
                                    controllerState->Fail(L"QueryInterface ICoreWebView2Controller", callbackResult);
                                    return S_OK;
                                }

                                if (!controllerState->ConfigureWebView())
                                {
                                    controllerState->failed = true;
                                }
                                return S_OK;
                            }).Get()
                    );
                    if (FAILED(callbackHr))
                    {
                        state->Fail(L"CreateCoreWebView2CompositionController", callbackHr);
                    }
                    return S_OK;
                }).Get()
        );
    }

    void Cleanup()
    {
        cancelled = true;
        ready = false;

        if (webView)
        {
            if (hasNavigationToken)
            {
                webView->remove_NavigationStarting(navigationToken);
            }
            if (hasFrameNavigationToken)
            {
                webView->remove_FrameNavigationStarting(frameNavigationToken);
            }
            if (hasResourceToken)
            {
                webView->remove_WebResourceRequested(resourceToken);
            }
            if (hasNewWindowToken)
            {
                webView->remove_NewWindowRequested(newWindowToken);
            }
            if (hasPermissionToken)
            {
                webView->remove_PermissionRequested(permissionToken);
            }
            if (hasNavigationCompletedToken)
            {
                webView->remove_NavigationCompleted(navigationCompletedToken);
            }
        }
        if (webView4 && hasDownloadToken)
        {
            webView4->remove_DownloadStarting(downloadToken);
        }

        if (compositionController)
        {
            const HRESULT hr = compositionController->put_RootVisualTarget(nullptr);
            if (FAILED(hr))
            {
                LwLog(L"WebWallpaperEngine: clearing composition visual failed hr=0x%08lX", static_cast<unsigned long>(hr));
            }
        }
        if (controller)
        {
            const HRESULT hr = controller->Close();
            if (FAILED(hr))
            {
                LwLog(L"WebWallpaperEngine: controller::Close failed hr=0x%08lX", static_cast<unsigned long>(hr));
            }
        }
        if (dcompVisualAttached && dcompRootVisual && dcompVisual)
        {
            HRESULT hr = dcompRootVisual->RemoveVisual(dcompVisual.Get());
            if (SUCCEEDED(hr))
            {
                hr = dcompDevice->Commit();
            }
            if (FAILED(hr))
            {
                LwLog(L"WebWallpaperEngine: removing WebView visual failed hr=0x%08lX", static_cast<unsigned long>(hr));
            }
            dcompVisualAttached = false;
        }
        webView4.Reset();
        webView.Reset();
        controller.Reset();
        compositionController.Reset();
        environment.Reset();
        dcompVisual.Reset();
        dcompRootVisual.Reset();
        dcompDevice.Reset();
        if (host && IsWindow(host))
        {
            ShowWindow(host, SW_HIDE);
            if (!DestroyWindow(host))
            {
                LwLog(L"WebWallpaperEngine: DestroyWindow failed error=%lu", GetLastError());
            }
        }
        host = nullptr;
    }
};

WebWallpaperEngine::~WebWallpaperEngine()
{
    Shutdown();
}

bool WebWallpaperEngine::Initialize(
    IDCompositionDevice* dcompDevice,
    IDCompositionVisual* rootVisual,
    const WallpaperDefinition& wallpaper,
    const RECT& monitorBounds)
{
    Shutdown();

    const int width = monitorBounds.right - monitorBounds.left;
    const int height = monitorBounds.bottom - monitorBounds.top;
    if (!dcompDevice || !rootVisual || wallpaper.type != WallpaperType::Web || width <= 0 || height <= 0)
    {
        LwLog(L"WebWallpaperEngine: invalid initialization parameters DCompDevice=%p rootVisual=%p size=%dx%d type=%u",
            dcompDevice, rootVisual, width, height, static_cast<unsigned>(wallpaper.type));
        return false;
    }

    std::wstring packagePath;
    if (!ResolvePackageDirectory(wallpaper.location, packagePath))
    {
        LwLog(L"WebWallpaperEngine: rejected Web source path=%s", wallpaper.location.c_str());
        return false;
    }

    auto state = std::make_shared<State>();
    state->threadId = GetCurrentThreadId();
    state->width = width;
    state->height = height;
    state->packagePath = std::move(packagePath);
    state->host = CreateWebHostWindow(width, height);
    if (!state->host || !state->InitializeComposition(dcompDevice, rootVisual))
    {
        state->Cleanup();
        return false;
    }
    if (!CreateProfileDirectory(state->profilePath))
    {
        state->Cleanup();
        return false;
    }

    const HRESULT hr = state->Start();
    if (FAILED(hr))
    {
        state->Fail(L"CreateCoreWebView2EnvironmentWithOptions", hr);
        state->Cleanup();
        return false;
    }

    LwLog(L"WebWallpaperEngine: environment initialization scheduled host=%p", state->host);
    m_state = std::move(state);
    return true;
}

bool WebWallpaperEngine::UpdateLayout(const RECT& monitorBounds)
{
    if (!m_state)
    {
        return false;
    }
    if (m_state->threadId != GetCurrentThreadId())
    {
        LwLog(L"WebWallpaperEngine: Resize must run on its owning UI thread");
        return false;
    }

    const int width = monitorBounds.right - monitorBounds.left;
    const int height = monitorBounds.bottom - monitorBounds.top;
    if (width <= 0 || height <= 0 || !m_state->host || !IsWindow(m_state->host))
    {
        return false;
    }

    if (!PositionOffscreenHost(m_state->host, width, height))
    {
        LwLog(L"WebWallpaperEngine: repositioning offscreen host failed error=%lu", GetLastError());
        return false;
    }

    m_state->width = width;
    m_state->height = height;
    if (!m_state->controller)
    {
        return !m_state->failed;
    }

    const RECT bounds = { 0, 0, width, height };
    const HRESULT hr = m_state->controller->put_Bounds(bounds);
    if (FAILED(hr))
    {
        m_state->Fail(L"Resize controller bounds", hr);
        return false;
    }
    return true;
}

void WebWallpaperEngine::Shutdown()
{
    if (!m_state)
    {
        return;
    }
    if (m_state->threadId != GetCurrentThreadId())
    {
        LwLog(L"WebWallpaperEngine: Shutdown must run on its owning UI thread");
        return;
    }

    m_state->Cleanup();
    m_state.reset();
}

bool WebWallpaperEngine::IsReady() const
{
    return m_state && m_state->ready;
}

bool WebWallpaperEngine::HasError() const
{
    return !m_state || m_state->failed;
}
