#include "common.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <shellapi.h>
#include <shlobj.h>

#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <thread>
#include <algorithm>
#include <vector>

#include "version.h"

#pragma comment(lib, "shell32.lib") // only understood by MSVC; MinGW gets it from CMake

namespace r2v {

std::wstring widen(const std::string & s) {
    if (s.empty()) return {};
    int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), (int)s.size(), nullptr, 0);
    std::wstring w(n, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.c_str(), (int)s.size(), w.data(), n);
    return w;
}

std::string narrow(const std::wstring & w) {
    if (w.empty()) return {};
    int n = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), (int)w.size(), nullptr, 0, nullptr, nullptr);
    std::string s(n, '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.c_str(), (int)w.size(), s.data(), n, nullptr, nullptr);
    return s;
}

static std::string env_dir(const wchar_t * var) {
    wchar_t buf[MAX_PATH * 2]{};
    DWORD n = GetEnvironmentVariableW(var, buf, (DWORD)std::size(buf));
    if (n == 0 || n >= std::size(buf)) return {};
    return narrow(buf);
}

std::string app_dir() {
    static std::string cached = env_dir(L"LOCALAPPDATA") + "\\Raster2Vector";
    return cached;
}
// The UI folder is stamped with the executable's build time, so a rebuilt
// app.js is a different URL and WebView2's cache cannot serve yesterday's page.
std::string build_stamp() {
    static const std::string stamp = [] {
        wchar_t path[MAX_PATH]{};
        GetModuleFileNameW(nullptr, path, MAX_PATH);
        WIN32_FILE_ATTRIBUTE_DATA d{};
        if (GetFileAttributesExW(path, GetFileExInfoStandard, &d)) {
            const uint64_t t = ((uint64_t)d.ftLastWriteTime.dwHighDateTime << 32) | d.ftLastWriteTime.dwLowDateTime;
            char buf[32];
            snprintf(buf, sizeof(buf), "%llx", (unsigned long long)(t / 600000000ull));
            return std::string(buf);
        }
        return std::string("0");
    }();
    return stamp;
}
std::string models_dir() { return app_dir() + "\\models"; }
std::string ui_dir()     { return app_dir() + "\\ui\\" + APP_VERSION + "-" + build_stamp(); }
std::string log_path()   { return app_dir() + "\\raster2vector.log"; }

void logf(const char * fmt, ...) {
    static std::mutex m;
    std::lock_guard<std::mutex> lock(m);

    SYSTEMTIME st{};
    GetLocalTime(&st);

    char msg[4096];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(msg, sizeof(msg), fmt, ap);
    va_end(ap);

    char line[4400];
    snprintf(line, sizeof(line), "[%02d:%02d:%02d.%03d] %s\n",
             st.wHour, st.wMinute, st.wSecond, st.wMilliseconds, msg);

    OutputDebugStringA(line);

    ensure_dir(app_dir());
    if (FILE * f = fopen(log_path().c_str(), "ab")) {
        fputs(line, f);
        fclose(f);
    }
}

void ensure_dir(const std::string & path) {
    if (path.empty()) return;
    // CreateDirectoryW makes one level only, and the app's data folder has
    // nested levels (%LOCALAPPDATA%\Raster2Vector\ui\<version>), so walk them.
    const std::wstring wide = widen(path);
    std::wstring partial;
    for (size_t i = 0; i < wide.size(); ++i) {
        partial += wide[i];
        const bool last = i + 1 == wide.size();
        if (wide[i] == L'\\' || wide[i] == L'/' || last) {
            if (partial.size() <= 1 || (partial.size() == 3 && partial[1] == L':')) continue; // "C:\"
            CreateDirectoryW(partial.c_str(), nullptr);
        }
    }
}

bool file_exists(const std::string & path) {
    DWORD a = GetFileAttributesW(widen(path).c_str());
    return a != INVALID_FILE_ATTRIBUTES && !(a & FILE_ATTRIBUTE_DIRECTORY);
}

uint64_t file_size(const std::string & path) {
    WIN32_FILE_ATTRIBUTE_DATA d{};
    if (!GetFileAttributesExW(widen(path).c_str(), GetFileExInfoStandard, &d)) return 0;
    return ((uint64_t)d.nFileSizeHigh << 32) | d.nFileSizeLow;
}

bool read_file(const std::string & path, std::string & out) {
    FILE * f = fopen(path.c_str(), "rb");
    if (!f) return false;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    out.resize((size_t)(n < 0 ? 0 : n));
    size_t got = out.empty() ? 0 : fread(out.data(), 1, out.size(), f);
    fclose(f);
    out.resize(got);
    return true;
}

bool write_file(const std::string & path, const std::string & data) {
    FILE * f = fopen(path.c_str(), "wb");
    if (!f) return false;
    size_t put = data.empty() ? 0 : fwrite(data.data(), 1, data.size(), f);
    fclose(f);
    return put == data.size();
}

// Deletions go to the Recycle Bin so a wrong click is recoverable.
bool remove_file(const std::string & path) {
    if (!file_exists(path) && GetFileAttributesW(widen(path).c_str()) == INVALID_FILE_ATTRIBUTES) return true;

    // SHFILEOPSTRUCT wants a double null-terminated list of paths.
    std::wstring list = widen(path);
    list.push_back(L'\0');

    SHFILEOPSTRUCTW op{};
    op.wFunc  = FO_DELETE;
    op.pFrom  = list.c_str();
    op.fFlags = FOF_ALLOWUNDO | FOF_NOCONFIRMATION | FOF_SILENT;
    return SHFileOperationW(&op) == 0;
}

bool rename_file(const std::string & from, const std::string & to) {
    return MoveFileExW(widen(from).c_str(), widen(to).c_str(), MOVEFILE_REPLACE_EXISTING) != 0;
}

std::vector<std::string> list_gguf(const std::string & dir) {
    std::vector<std::string> out;
    WIN32_FIND_DATAW fd{};
    HANDLE h = FindFirstFileW(widen(dir + "\\*.gguf").c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return out;
    do {
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
        out.push_back(dir + "\\" + narrow(fd.cFileName));
    } while (FindNextFileW(h, &fd));
    FindClose(h);
    std::sort(out.begin(), out.end());
    return out;
}

std::string format_bytes(uint64_t n) {
    char buf[64];
    if (n >= 1024ull * 1024 * 1024) snprintf(buf, sizeof(buf), "%.2f GB", n / 1073741824.0);
    else if (n >= 1024 * 1024)      snprintf(buf, sizeof(buf), "%.0f MB", n / 1048576.0);
    else                            snprintf(buf, sizeof(buf), "%llu B", (unsigned long long)n);
    return buf;
}

std::string format_gb(uint64_t bytes) {
    char buf[32];
    snprintf(buf, sizeof(buf), "%.1f GB", bytes / 1073741824.0);
    return buf;
}

std::string lower(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return (char)tolower(c); });
    return s;
}

std::string base_name(const std::string & path) {
    size_t p = path.find_last_of("\\/");
    return p == std::string::npos ? path : path.substr(p + 1);
}

std::string dir_name(const std::string & path) {
    size_t p = path.find_last_of("\\/");
    return p == std::string::npos ? std::string() : path.substr(0, p);
}

std::string base64_encode(const std::string & data) {
    static const char * tbl = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    out.reserve((data.size() + 2) / 3 * 4);
    size_t i = 0;
    while (i + 2 < data.size()) {
        uint32_t v = (uint8_t)data[i] << 16 | (uint8_t)data[i + 1] << 8 | (uint8_t)data[i + 2];
        out += tbl[(v >> 18) & 63];
        out += tbl[(v >> 12) & 63];
        out += tbl[(v >> 6) & 63];
        out += tbl[v & 63];
        i += 3;
    }
    if (i + 1 == data.size()) {
        uint32_t v = (uint8_t)data[i] << 16;
        out += tbl[(v >> 18) & 63];
        out += tbl[(v >> 12) & 63];
        out += "==";
    } else if (i + 2 == data.size()) {
        uint32_t v = (uint8_t)data[i] << 16 | (uint8_t)data[i + 1] << 8;
        out += tbl[(v >> 18) & 63];
        out += tbl[(v >> 12) & 63];
        out += tbl[(v >> 6) & 63];
        out += '=';
    }
    return out;
}

uint64_t now_ms() {
    return GetTickCount64();
}

bool base64_decode(const std::string & text, std::string & out) {
    static int8_t tbl[256];
    static bool init = false;
    if (!init) {
        for (int i = 0; i < 256; ++i) tbl[i] = -1;
        const char * a = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
        for (int i = 0; i < 64; ++i) tbl[(unsigned char)a[i]] = (int8_t)i;
        init = true;
    }

    out.clear();
    out.reserve(text.size() / 4 * 3);

    uint32_t acc = 0;
    int bits = 0;
    for (unsigned char c : text) {
        if (c == '=') break;
        const int8_t v = tbl[c];
        if (v < 0) continue; // newlines and stray whitespace
        acc = (acc << 6) | (uint32_t)v;
        bits += 6;
        if (bits >= 8) {
            bits -= 8;
            out += (char)((acc >> bits) & 0xFF);
        }
    }
    return true;
}

int physical_cores() {
    static const int cores = [] {
        DWORD len = 0;
        GetLogicalProcessorInformationEx(RelationProcessorCore, nullptr, &len);
        if (len == 0) return (int)std::max(1u, std::thread::hardware_concurrency()) / 2;

        std::vector<uint8_t> buf(len);
        if (!GetLogicalProcessorInformationEx(RelationProcessorCore,
                                              (PSYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX)buf.data(), &len)) {
            return (int)std::max(1u, std::thread::hardware_concurrency()) / 2;
        }

        int n = 0;
        for (DWORD off = 0; off < len;) {
            auto * e = (PSYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX)(buf.data() + off);
            ++n;
            off += e->Size;
        }
        return std::max(1, n);
    }();
    return cores;
}

} // namespace r2v
