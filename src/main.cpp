// Entry point. Order matters: DPI before any window is created, COM before
// WebView2 or any shell dialog is touched, and the data folders before the
// first log line is written.
//
// Command line:
//   --selftest                 headless checks, exit code 0 when they pass
//   --convert <image>          full run, SVG on stdout
//     [--model <gguf>] [--mmproj <gguf>] [--ctx <n>] [--out <file>]

#include "common.h"
#include "crash_handler.h"
#include "selftest.h"
#include "update_check.h"
#include "version.h"
#include "window.h"

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <objbase.h>
#include <shellapi.h>

#include <cstdio>
#include <string>
#include <vector>

namespace {

std::vector<std::wstring> args() {
    int n = 0;
    LPWSTR * argv = CommandLineToArgvW(GetCommandLineW(), &n);
    std::vector<std::wstring> out;
    for (int i = 0; i < n; ++i) out.push_back(argv[i]);
    LocalFree(argv);
    return out;
}

bool has(const std::vector<std::wstring> & a, const wchar_t * flag) {
    for (const auto & s : a) if (s == flag) return true;
    return false;
}

std::wstring value(const std::vector<std::wstring> & a, const wchar_t * flag) {
    for (size_t i = 0; i + 1 < a.size(); ++i) if (a[i] == flag) return a[i + 1];
    return {};
}

void attach_console() {
    // When the caller already gave us a pipe or a console (a shell running the
    // app), leave the standard handles alone; rebinding them to CONOUT$ would
    // send the output nowhere the caller can see.
    HANDLE out = GetStdHandle(STD_OUTPUT_HANDLE);
    if (out && out != INVALID_HANDLE_VALUE && GetFileType(out) != FILE_TYPE_UNKNOWN) return;

    if (!AttachConsole(ATTACH_PARENT_PROCESS) && !AllocConsole()) return;
    FILE * dummy = nullptr;
    freopen_s(&dummy, "CONOUT$", "w", stdout);
    freopen_s(&dummy, "CONOUT$", "w", stderr);
}

} // namespace

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR, int show_cmd) {
    const auto argv = args();

    r2v::install_crash_handler();

    r2v::ensure_dir(r2v::app_dir());
    r2v::ensure_dir(r2v::models_dir());

    if (has(argv, L"--selftest") || has(argv, L"--convert") || has(argv, L"--download")
        || has(argv, L"--check-update")) {
        attach_console();

        // The shell dialogs, WIC and WebView2 all need an apartment; the
        // headless paths use WIC and WinHTTP, so COM comes up first here too.
        const HRESULT com = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);

        int rc = 0;
        if (has(argv, L"--check-update")) {
            std::string tag, url;
            if (!r2v::check_for_update(tag, url)) {
                printf("check failed\n");
                return 1;
            }
            printf("latest: %s\nthis:   %s\nnewer:  %s\npage:   %s\n", tag.c_str(), APP_VERSION,
                   r2v::compare_versions(tag, APP_VERSION) > 0 ? "yes" : "no", url.c_str());
        } else if (has(argv, L"--selftest")) {
            rc = r2v::selftest();
        } else if (has(argv, L"--download")) {
            const std::wstring file = value(argv, L"--download");
            if (file.empty()) {
                fprintf(stderr, "usage: Raster2Vector --download <file-in-the-repo.gguf>\n");
                return 2;
            }
            rc = r2v::download_cli(r2v::narrow(file));
        } else {
            const std::wstring image = value(argv, L"--convert");
            if (image.empty()) {
                fprintf(stderr, "usage: Raster2Vector --convert <image.png> [--model x.gguf] [--mmproj y.gguf]\n");
                return 2;
            }
            int ctx = 8192;
            const std::wstring ctxs = value(argv, L"--ctx");
            if (!ctxs.empty()) ctx = _wtoi(ctxs.c_str());
            int tokens = 0;
            const std::wstring toks = value(argv, L"--tokens");
            if (!toks.empty()) tokens = _wtoi(toks.c_str());
            rc = r2v::convert_cli(r2v::narrow(image), r2v::narrow(value(argv, L"--model")),
                                  r2v::narrow(value(argv, L"--mmproj")), ctx, tokens,
                                  has(argv, L"--cpu"),
                                  r2v::narrow(value(argv, L"--out")));
        }
        if (SUCCEEDED(com)) CoUninitialize();
        return rc;
    }

    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);

    if (FAILED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE))) {
        MessageBoxW(nullptr, L"COM could not be initialised.", L"Raster2Vector", MB_ICONERROR);
        return 1;
    }

    // One instance: a second launch brings the first window forward instead of
    // starting a second copy that would fight over the same model folder.
    HANDLE once = CreateMutexW(nullptr, TRUE, L"Raster2Vector_SingleInstance");
    if (once && GetLastError() == ERROR_ALREADY_EXISTS) {
        if (HWND other = FindWindowW(L"Raster2VectorMain", nullptr)) {
            ShowWindow(other, SW_RESTORE);
            SetForegroundWindow(other);
        }
        CoUninitialize();
        return 0;
    }

    int rc = r2v::run(instance, show_cmd, r2v::narrow(value(argv, L"--demo")));

    if (once) CloseHandle(once);
    CoUninitialize();
    return rc;
}
