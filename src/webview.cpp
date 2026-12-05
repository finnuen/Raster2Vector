#include "webview.h"
#include "common.h"
#include "resource.h"

#include <WebView2.h>

#include <atomic>
#include <cstdint>
#include <functional>
#include <string>

namespace r2v {

namespace {

HMODULE g_loader = nullptr;

using CreateEnvFn = HRESULT (STDMETHODCALLTYPE *)(PCWSTR browser_exe_folder, PCWSTR user_data_folder,
                                                  ICoreWebView2EnvironmentOptions *,
                                                  ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler *);

CreateEnvFn g_create_env = nullptr;

std::string read_resource(int id, bool & ok) {
    ok = false;
    HRSRC res = FindResourceW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(id), RT_RCDATA);
    if (!res) return {};
    HGLOBAL handle = LoadResource(GetModuleHandleW(nullptr), res);
    if (!handle) return {};
    const void * data = LockResource(handle);
    DWORD size = SizeofResource(GetModuleHandleW(nullptr), res);
    if (!data || !size) return {};
    ok = true;
    return std::string((const char *)data, size);
}

// The loader DLL changes rarely; write it only when missing or a different size.
bool extract_loader(std::string & err) {
    const std::string path = app_dir() + "\\WebView2Loader.dll";
    bool ok = false;
    std::string bytes = read_resource(IDR_WEBVIEW2_LOADER, ok);
    if (!ok) { err = "The WebView2 loader is missing from this build."; return false; }

    if (!file_exists(path) || file_size(path) != bytes.size()) {
        ensure_dir(app_dir());
        if (!write_file(path, bytes) && !file_exists(path)) {
            err = "Cannot write " + path;
            return false;
        }
    }
    return true;
}

// MinGW's MIDL_INTERFACE drops the uuid attribute, so __uuidof cannot be used
// on these interfaces; the SDK ships IID_ constants, which is what is used here.
template <class I>
struct ComBase : I {
    std::atomic<ULONG> ref{1};
    const IID & iid;

    explicit ComBase(const IID & id) : iid(id) {}

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void ** ppv) override {
        if (!ppv) return E_POINTER;
        if (IsEqualIID(riid, iid) || IsEqualIID(riid, IID_IUnknown)) {
            *ppv = static_cast<I *>(this);
            AddRef();
            return S_OK;
        }
        *ppv = nullptr;
        return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return ++ref; }
    ULONG STDMETHODCALLTYPE Release() override {
        ULONG r = --ref;
        if (r == 0) delete this;
        return r;
    }

protected:
    virtual ~ComBase() = default;
};

struct EnvHandler : ComBase<ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler> {
    EnvHandler()
        : ComBase(IID_ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler) {}
    std::function<HRESULT(HRESULT, ICoreWebView2Environment *)> fn;
    HRESULT STDMETHODCALLTYPE Invoke(HRESULT hr, ICoreWebView2Environment * env) override {
        return fn(hr, env);
    }
};

struct ControllerHandler : ComBase<ICoreWebView2CreateCoreWebView2ControllerCompletedHandler> {
    ControllerHandler()
        : ComBase(IID_ICoreWebView2CreateCoreWebView2ControllerCompletedHandler) {}
    std::function<HRESULT(HRESULT, ICoreWebView2Controller *)> fn;
    HRESULT STDMETHODCALLTYPE Invoke(HRESULT hr, ICoreWebView2Controller * c) override {
        return fn(hr, c);
    }
};

struct MessageHandler : ComBase<ICoreWebView2WebMessageReceivedEventHandler> {
    MessageHandler()
        : ComBase(IID_ICoreWebView2WebMessageReceivedEventHandler) {}
    std::function<HRESULT(ICoreWebView2 *, ICoreWebView2WebMessageReceivedEventArgs *)> fn;
    HRESULT STDMETHODCALLTYPE Invoke(ICoreWebView2 * sender,
                                     ICoreWebView2WebMessageReceivedEventArgs * args) override {
        return fn(sender, args);
    }
};

struct NavHandler : ComBase<ICoreWebView2NavigationCompletedEventHandler> {
    NavHandler()
        : ComBase(IID_ICoreWebView2NavigationCompletedEventHandler) {}
    std::function<HRESULT(ICoreWebView2 *, ICoreWebView2NavigationCompletedEventArgs *)> fn;
    HRESULT STDMETHODCALLTYPE Invoke(ICoreWebView2 * sender,
                                     ICoreWebView2NavigationCompletedEventArgs * args) override {
        return fn(sender, args);
    }
};

} // namespace

bool extract_ui(std::string & err) {
    ensure_dir(ui_dir());
    struct Entry { int id; const char * name; } entries[] = {
        {IDR_UI_HTML, "index.html"},
        {IDR_UI_CSS,  "app.css"},
        {IDR_UI_JS,   "app.js"},
    };
    for (const auto & e : entries) {
        bool ok = false;
        std::string bytes = read_resource(e.id, ok);
        if (!ok) { err = std::string("The UI resource is missing: ") + e.name; return false; }
        if (!write_file(ui_dir() + "\\" + e.name, bytes)) {
            err = std::string("Cannot write the UI to ") + ui_dir();
            return false;
        }
    }

    // Earlier builds' folders are dead weight; they are this app's own files.
    WIN32_FIND_DATAW fd{};
    const std::string parent = app_dir() + "\\ui";
    HANDLE h = FindFirstFileW(widen(parent + "\\*").c_str(), &fd);
    if (h != INVALID_HANDLE_VALUE) {
        do {
            if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) continue;
            const std::string name = narrow(fd.cFileName);
            if (name == "." || name == "..") continue;
            const std::string full = parent + "\\" + name;
            if (full == ui_dir()) continue;
            remove_file(full);
        } while (FindNextFileW(h, &fd));
        FindClose(h);
    }
    return true;
}

WebViewHost::WebViewHost() = default;

WebViewHost::~WebViewHost() {
    if (controller_) {
        auto * c = (ICoreWebView2Controller *)controller_;
        if (webview_) {
            auto * w = (ICoreWebView2 *)webview_;
            if (token_.value != 0) w->remove_WebMessageReceived(token_);
            w->Release();
            webview_ = nullptr;
        }
        c->Close();
        c->Release();
        controller_ = nullptr;
    }
}

bool WebViewHost::create(HWND parent, MessageFn on_message, std::string & err) {
    parent_ = parent;
    on_message_ = std::move(on_message);

    if (!g_create_env) {
        if (!extract_loader(err)) return false;

        const std::string dll = app_dir() + "\\WebView2Loader.dll";
        g_loader = LoadLibraryW(widen(dll).c_str());
        if (!g_loader) {
            err = "The WebView2 loader could not be loaded from " + dll;
            return false;
        }
        g_create_env = (CreateEnvFn)GetProcAddress(g_loader, "CreateCoreWebView2EnvironmentWithOptions");
        if (!g_create_env) {
            err = "This WebView2 loader does not export CreateCoreWebView2EnvironmentWithOptions.";
            return false;
        }
    }

    if (!extract_ui(err)) return false;

    const std::string user_data = app_dir() + "\\webview";
    ensure_dir(user_data);

    auto * handler = new EnvHandler();
    handler->fn = [this](HRESULT hr, ICoreWebView2Environment * env) -> HRESULT {
        on_environment_ready(hr, env);
        return S_OK;
    };

    HRESULT hr = g_create_env(nullptr, widen(user_data).c_str(), nullptr, handler);
    handler->Release();
    if (FAILED(hr)) {
        err = "WebView2 could not be started. The WebView2 Runtime (included with Windows 11) "
              "is required. HRESULT " + std::to_string((long)hr);
        return false;
    }
    return true;
}

void WebViewHost::on_environment_ready(HRESULT hr, void * environment) {
    if (FAILED(hr) || !environment) {
        logf("webview: environment failed 0x%08lx", (unsigned long)hr);
        MessageBoxW(parent_, L"The WebView2 Runtime could not be created.\n\n"
                             L"Install the Microsoft Edge WebView2 Runtime and start the app again.",
                    L"Raster2Vector", MB_ICONERROR);
        PostQuitMessage(1);
        return;
    }

    auto * handler = new ControllerHandler();
    handler->fn = [this](HRESULT hr2, ICoreWebView2Controller * c) -> HRESULT {
        on_controller_ready(hr2, c);
        return S_OK;
    };

    ((ICoreWebView2Environment *)environment)->CreateCoreWebView2Controller(parent_, handler);
    handler->Release();
}

void WebViewHost::on_controller_ready(HRESULT hr, void * controller) {
    if (FAILED(hr) || !controller) {
        logf("webview: controller failed 0x%08lx", (unsigned long)hr);
        MessageBoxW(parent_, L"The browser control could not be created.", L"Raster2Vector", MB_ICONERROR);
        PostQuitMessage(1);
        return;
    }

    auto * c = (ICoreWebView2Controller *)controller;
    // The reference handed to this callback is released by the caller when it
    // returns; without AddRef the controller — and with it the browser process
    // — would be destroyed the instant this function ends, leaving an empty
    // window that never navigates.
    c->AddRef();
    controller_ = c;

    RECT rc{};
    GetClientRect(parent_, &rc);
    c->put_Bounds(rc);

    // A transparent background until the page paints, so the window does not
    // flash white under a dark UI.
    ICoreWebView2Controller2 * c2 = nullptr;
    if (SUCCEEDED(c->QueryInterface(IID_ICoreWebView2Controller2, (void **)&c2))) {
        COREWEBVIEW2_COLOR bg{ 0, 0x14, 0x16, 0x1a };
        c2->put_DefaultBackgroundColor(bg);
        c2->Release();
    }

    // The host window handles dropped files itself (see WM_DROPFILES), so the
    // WebView must not swallow them.
    ICoreWebView2Controller4 * c4 = nullptr;
    if (SUCCEEDED(c->QueryInterface(IID_ICoreWebView2Controller4, (void **)&c4))) {
        c4->put_AllowExternalDrop(FALSE);
        c4->Release();
    }

    ICoreWebView2 * w = nullptr;
    if (SUCCEEDED(c->get_CoreWebView2(&w)) && w) {
        webview_ = w;

        ICoreWebView2Settings * settings = nullptr;
        if (SUCCEEDED(w->get_Settings(&settings)) && settings) {
            settings->put_AreDefaultContextMenusEnabled(FALSE);
            settings->put_IsStatusBarEnabled(FALSE);
            settings->put_IsZoomControlEnabled(FALSE);
            settings->put_AreDevToolsEnabled(TRUE);
            settings->Release();
        }

        auto * handler = new MessageHandler();
        handler->fn = [this](ICoreWebView2 *, ICoreWebView2WebMessageReceivedEventArgs * args) -> HRESULT {
            LPWSTR raw = nullptr;
            if (SUCCEEDED(args->TryGetWebMessageAsString(&raw)) && raw) {
                std::string msg = narrow(raw);
                CoTaskMemFree(raw);
                if (on_message_) on_message_(msg);
            }
            return S_OK;
        };
        w->add_WebMessageReceived(handler, &token_);
        handler->Release();

        // A page that fails to load leaves an empty window, which is
        // indistinguishable from a page that renders nothing, so the outcome
        // goes into the log.
        auto * nav = new NavHandler();
        nav->fn = [](ICoreWebView2 *, ICoreWebView2NavigationCompletedEventArgs * args) -> HRESULT {
            BOOL ok = FALSE;
            COREWEBVIEW2_WEB_ERROR_STATUS status = COREWEBVIEW2_WEB_ERROR_STATUS_UNKNOWN;
            args->get_IsSuccess(&ok);
            args->get_WebErrorStatus(&status);
            logf("webview: navigation %s (status %d)", ok ? "ok" : "failed", (int)status);
            return S_OK;
        };
        EventRegistrationToken nav_token{};
        w->add_NavigationCompleted(nav, &nav_token);
        nav->Release();

        // The UI is served over a virtual host rather than file://, so the page
        // behaves like a normal secure origin (localStorage, fetch, DevTools).
        // If this runtime is too old for that interface, file:// still loads
        // the page — the bridge works either way.
        bool mapped = false;
        ICoreWebView2_3 * w3 = nullptr;
        if (SUCCEEDED(w->QueryInterface(IID_ICoreWebView2_3, (void **)&w3))) {
            mapped = SUCCEEDED(w3->SetVirtualHostNameToFolderMapping(
                L"raster2vector.local", widen(ui_dir()).c_str(),
                COREWEBVIEW2_HOST_RESOURCE_ACCESS_KIND_DENY_CORS));
            w3->Release();
        }

        if (mapped) {
            logf("webview: serving %s as https://raster2vector.local/", ui_dir().c_str());
            w->Navigate(L"https://raster2vector.local/index.html");
        } else {
            std::wstring file_url = widen(ui_dir());
            for (auto & c : file_url) if (c == L'\\') c = L'/';
            file_url = L"file:///" + file_url + L"/index.html";
            logf("webview: virtual host unavailable, loading %s", narrow(file_url).c_str());
            w->Navigate(file_url.c_str());
        }
    }
}

void WebViewHost::resize() {
    if (!controller_ || !parent_) return;
    RECT rc{};
    GetClientRect(parent_, &rc);
    ((ICoreWebView2Controller *)controller_)->put_Bounds(rc);
}

void WebViewHost::post_json(const std::string & json) {
    if (!webview_) return;
    ((ICoreWebView2 *)webview_)->PostWebMessageAsJson(widen(json).c_str());
}

void WebViewHost::focus() {
    if (controller_) ((ICoreWebView2Controller *)controller_)->MoveFocus(COREWEBVIEW2_MOVE_FOCUS_REASON_PROGRAMMATIC);
}

} // namespace r2v
