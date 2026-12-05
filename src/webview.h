// Hosts the UI in WebView2. The UI is HTML because the app has to render a
// half-finished SVG sixty times a second, and the engine that can do that is
// already on the machine.
#pragma once

#include <functional>
#include <string>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <WebView2.h>

namespace r2v {

class WebViewHost {
public:
    using MessageFn = std::function<void(const std::string & json)>;

    WebViewHost();
    ~WebViewHost();

    bool create(HWND parent, MessageFn on_message, std::string & err);
    void resize();
    void post_json(const std::string & json);
    void focus();
    bool ok() const { return webview_ != nullptr; }

private:
    void on_environment_ready(HRESULT hr, void * environment);
    void on_controller_ready(HRESULT hr, void * controller);

    HWND parent_ = nullptr;
    void * controller_ = nullptr;   // ICoreWebView2Controller
    void * webview_ = nullptr;      // ICoreWebView2
    EventRegistrationToken token_{};
    MessageFn on_message_;
};

// Writes the embedded UI files into %LOCALAPPDATA%\Raster2Vector\ui\<version>.
// The page is served from there, so it can be inspected with DevTools.
bool extract_ui(std::string & err);

} // namespace r2v
