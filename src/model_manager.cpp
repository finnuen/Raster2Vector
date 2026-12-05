#include "model_manager.h"
#include "common.h"
#include "gguf_info.h"
#include "settings.h"

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <winhttp.h>

#include <cstdio>
#include <cstdlib>

#pragma comment(lib, "winhttp.lib")

namespace r2v {

namespace {

const char * kRepoBase = "https://huggingface.co/Xylolabs/Unlimited-SVG-GGUF/resolve/main/";

std::wstring host_of(const wchar_t * url, std::wstring & path) {
    URL_COMPONENTS uc{};
    uc.dwStructSize = sizeof(uc);
    uc.dwHostNameLength = (DWORD)-1;
    uc.dwUrlPathLength  = (DWORD)-1;
    wchar_t host[256]{};
    wchar_t rest[2048]{};
    uc.lpszHostName = host;
    uc.dwHostNameLength = (DWORD)std::size(host);
    uc.lpszUrlPath = rest;
    uc.dwUrlPathLength = (DWORD)std::size(rest);
    if (!WinHttpCrackUrl(url, 0, 0, &uc)) return {};
    path = rest;
    return host;
}

// Sockets are opened in WinHTTP as a chain: closing the session closes the
// request with it, and closing only the request leaves the session behind.
// One struct owns all three so a download cannot leak a handle.
struct Get {
    HINTERNET req = nullptr;
    HINTERNET conn = nullptr;
    HINTERNET ses = nullptr;

    ~Get() {
        if (req) WinHttpCloseHandle(req);
        if (conn) WinHttpCloseHandle(conn);
        if (ses) WinHttpCloseHandle(ses);
    }
};

bool open_get(const std::wstring & full_url, uint64_t resume_from, Get & g, std::wstring & err) {
    std::wstring path;
    std::wstring host = host_of(full_url.c_str(), path);
    if (host.empty()) { err = L"bad URL"; return false; }

    g.ses = WinHttpOpen(L"Raster2Vector/1.0", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY,
                        WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!g.ses) { err = L"WinHttpOpen failed"; return false; }

    g.conn = WinHttpConnect(g.ses, host.c_str(), INTERNET_DEFAULT_HTTPS_PORT, 0);
    if (!g.conn) { err = L"cannot connect"; return false; }

    g.req = WinHttpOpenRequest(g.conn, L"GET", path.c_str(), nullptr,
                               WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES,
                               WINHTTP_FLAG_SECURE);
    if (!g.req) { err = L"cannot open request"; return false; }

    if (resume_from > 0) {
        wchar_t range[64];
        swprintf(range, std::size(range), L"Range: bytes=%llu-", (unsigned long long)resume_from);
        WinHttpAddRequestHeaders(g.req, range, (DWORD)-1, WINHTTP_ADDREQ_FLAG_ADD);
    }

    if (!WinHttpSendRequest(g.req, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0)
        || !WinHttpReceiveResponse(g.req, nullptr)) {
        err = L"request failed";
        return false;
    }
    return true;
}

} // namespace

ModelManager::ModelManager() { scan(); }

const std::vector<Quant> & ModelManager::quants() {
    // Sizes are the byte counts the repository serves, not the rounded figures
    // on the model card: a download is checked against them.
    static const std::vector<Quant> q = {
        {"IQ4_XS", "Unlimited-SVG-IQ4_XS.gguf", 1640745760ull, "smallest"},
        {"Q4_K_M", "Unlimited-SVG-Q4_K_M.gguf", 1950175520ull, "balanced"},
        {"Q5_K_M", "Unlimited-SVG-Q5_K_M.gguf", 2219057440ull, "recommended"},
        {"Q6_K",   "Unlimited-SVG-Q6_K.gguf",   2613124640ull, "high quality"},
        {"Q8_0",   "Unlimited-SVG-Q8_0.gguf",   3125988640ull, "near lossless"},
        {"BF16",   "Unlimited-SVG-BF16.gguf",   5876426816ull, "full precision"},
    };
    return q;
}

const char * ModelManager::repo_url()        { return "https://huggingface.co/Xylolabs/Unlimited-SVG-GGUF"; }
const char * ModelManager::projector_file()  { return "mmproj-Unlimited-SVG-BF16.gguf"; }

std::string ModelManager::path_for_quant(const std::string & quant_id) const {
    for (const auto & q : quants()) {
        if (q.id == quant_id) return models_dir() + "\\" + q.file;
    }
    return {};
}

bool ModelManager::have_quant(const std::string & quant_id) const {
    std::string p = path_for_quant(quant_id);
    return !p.empty() && file_exists(p);
}

std::string ModelManager::projector_path() const {
    for (const auto & p : projectors_) return p.path;
    return {};
}

void ModelManager::scan() {
    text_models_.clear();
    projectors_.clear();
    scan_dir(models_dir());

    // Files the user added from somewhere else stay registered by path.
    Settings s;
    s.load();
    for (const auto & p : s.extra_models)    scan_dir(p);
    for (const auto & p : s.extra_mmproj)    scan_dir(p);
}

void ModelManager::scan_dir(const std::string & dir) {
    if (dir.empty()) return;

    std::string path = dir;
    // A path to a file was passed directly (an added model).
    if (lower(path).size() > 5 && lower(path).substr(lower(path).size() - 5) == ".gguf") {
        if (!file_exists(path)) return;
    } else {
        auto files = list_gguf(dir);
        for (const auto & f : files) {
            LocalFile lf;
            lf.path  = f;
            lf.label = base_name(f);
            lf.bytes = file_size(f);
            GgufInfo gi = read_gguf_info(f);
            if (!gi.ok) {
                logf("model scan: %s: %s", f.c_str(), gi.error.c_str());
                continue;
            }
            lf.arch      = gi.arch;
            lf.projector = gi.projector;
            lf.is_projector = gi.arch == "clip";

            if (lf.is_projector) {
                if (gi.projector == "unlimitedsvg") projectors_.push_back(lf);
                else logf("model scan: ignoring projector type '%s' in %s", gi.projector.c_str(), f.c_str());
            } else if (gi.arch == "deepseek2-ocr") {
                text_models_.push_back(lf);
            } else {
                logf("model scan: ignoring '%s' model in %s", gi.arch.c_str(), f.c_str());
            }
        }
        return;
    }

    // Single file handed in.
    LocalFile lf;
    lf.path  = path;
    lf.label = base_name(path);
    lf.bytes = file_size(path);
    GgufInfo gi = read_gguf_info(path);
    if (!gi.ok) { logf("model add: %s: %s", path.c_str(), gi.error.c_str()); return; }

    lf.arch      = gi.arch;
    lf.projector = gi.projector;
    lf.is_projector = gi.arch == "clip";
    if (lf.is_projector && gi.projector == "unlimitedsvg") projectors_.push_back(lf);
    else if (!lf.is_projector && gi.arch == "deepseek2-ocr") text_models_.push_back(lf);
}

bool ModelManager::add_file(const std::string & path, std::string & err) {
    if (!file_exists(path)) { err = "File not found."; return false; }

    GgufInfo gi = read_gguf_info(path);
    if (!gi.ok) { err = "Not a readable GGUF file (" + gi.error + ")."; return false; }

    Settings s;
    s.load();

    if (gi.arch == "clip") {
        if (gi.projector != "unlimitedsvg") {
            err = "That is a vision projector, but not the one this model uses (found '" + gi.projector + "').";
            return false;
        }
        if (std::string(gi.name).empty()) gi.name = base_name(path);
        s.extra_mmproj.push_back(path);
        s.mmproj = path;
        s.save();
        scan();
        return true;
    }

    if (gi.arch != "deepseek2-ocr") {
        err = "That model is '" + gi.arch + "'. This app only runs Unlimited-SVG (deepseek2-ocr).";
        return false;
    }

    s.extra_models.push_back(path);

    // Register it as the chosen quant by matching the file name when it is one
    // of the known quants, otherwise keep the path as a plain extra model.
    for (const auto & q : quants()) {
        if (lower(base_name(path)) == lower(q.file)) { s.quant = q.id; break; }
    }
    s.save();
    scan();
    return true;
}

uint64_t ModelManager::remote_size(const std::string & hf_file) {
    std::wstring url = widen(std::string(kRepoBase) + hf_file);
    std::wstring err;
    Get g;
    if (!open_get(url, 0, g, err)) return 0;

    uint64_t total = 0;
    wchar_t buf[128]{};
    DWORD len = sizeof(buf);
    if (WinHttpQueryHeaders(g.req, WINHTTP_QUERY_CONTENT_LENGTH, WINHTTP_HEADER_NAME_BY_INDEX,
                            buf, &len, WINHTTP_NO_HEADER_INDEX)) {
        total = _wcstoui64(buf, nullptr, 10);
    }
    return total;
}

bool ModelManager::download(const std::string & hf_file, uint64_t expect_bytes, ProgressFn progress,
                            const std::atomic<bool> & cancel, std::string & err) {
    ensure_dir(models_dir());

    const std::string final_path = models_dir() + "\\" + hf_file;
    const std::string part_path  = final_path + ".part";

    if (file_exists(final_path) && (expect_bytes == 0 || file_size(final_path) == expect_bytes)) {
        if (progress) progress(file_size(final_path), file_size(final_path));
        return true;
    }

    uint64_t resume = file_exists(part_path) ? file_size(part_path) : 0;

    std::wstring werr;
    Get g;
    if (!open_get(widen(std::string(kRepoBase) + hf_file), resume, g, werr)) {
        err = narrow(werr);
        return false;
    }
    HINTERNET req = g.req;

    DWORD status = 0;
    DWORD slen = sizeof(status);
    WinHttpQueryHeaders(req, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                        WINHTTP_HEADER_NAME_BY_INDEX, &status, &slen, WINHTTP_NO_HEADER_INDEX);

    uint64_t total = expect_bytes;
    {
        wchar_t buf[128]{};
        DWORD len = sizeof(buf);
        if (WinHttpQueryHeaders(req, WINHTTP_QUERY_CONTENT_LENGTH, WINHTTP_HEADER_NAME_BY_INDEX,
                                buf, &len, WINHTTP_NO_HEADER_INDEX)) {
            uint64_t cl = _wcstoui64(buf, nullptr, 10);
            total = status == 206 ? resume + cl : cl;
        }
    }

    FILE * f = nullptr;
    if (status == 206) {
        f = fopen(part_path.c_str(), "ab");
    } else if (status == 200) {
        // The server ignored the range request: start over rather than append
        // a second copy of the file to the partial one.
        resume = 0;
        f = fopen(part_path.c_str(), "wb");
    } else if (status == 416) {
        // "Range not satisfiable" means the partial file is at least as large
        // as the file the server has. Either the download is already complete
        // (the usual case after an interrupted rename) or the file changed.
        uint64_t remote = 0;
        wchar_t range[128]{};
        DWORD range_len = sizeof(range);
        if (WinHttpQueryHeaders(req, WINHTTP_QUERY_CONTENT_RANGE, WINHTTP_HEADER_NAME_BY_INDEX,
                                range, &range_len, WINHTTP_NO_HEADER_INDEX)) {
            const wchar_t * slash = wcschr(range, L'/');
            if (slash) remote = _wcstoui64(slash + 1, nullptr, 10);
        }

        if (remote && remote == resume) {
            if (!rename_file(part_path, final_path)) {
                err = "cannot rename the finished download";
                return false;
            }
            if (progress) progress(resume, resume);
            return true;
        }

        // The partial file does not match anything on the server: drop it and
        // ask again, once.
        static thread_local bool restarted = false;
        if (!restarted) {
            restarted = true;
            FILE * t = fopen(part_path.c_str(), "wb");
            if (t) fclose(t);
            bool ok = download(hf_file, expect_bytes, progress, cancel, err);
            restarted = false;
            return ok;
        }
        err = "the partial download does not match the file on the server; start it again";
        return false;
    } else {
        err = "HTTP " + std::to_string(status) + " while downloading " + hf_file;
        return false;
    }

    if (!f) {
        err = "cannot write into " + models_dir();
        return false;
    }

    uint64_t got = resume;
    bool ok = true;
    std::vector<uint8_t> buf(1 << 18);

    for (;;) {
        if (cancel.load()) { err = "cancelled"; ok = false; break; }

        DWORD read = 0;
        if (!WinHttpReadData(req, buf.data(), (DWORD)buf.size(), &read)) {
            err = "connection dropped at " + format_bytes(got);
            ok = false;
            break;
        }
        if (read == 0) break;

        if (fwrite(buf.data(), 1, read, f) != read) {
            err = "write failed (disk full?)";
            ok = false;
            break;
        }
        got += read;
        if (progress) progress(got, total ? total : got);
    }

    fclose(f);

    if (!ok) return false;

    if (total && got != total) {
        err = "incomplete download: " + format_bytes(got) + " of " + format_bytes(total);
        return false;
    }
    if (expect_bytes && got != expect_bytes) {
        // The table is a hint for the UI and for the VRAM arithmetic; the
        // server's own size is the truth, so a drift is logged, not fatal.
        logf("download: %s is %llu bytes, the table says %llu", hf_file.c_str(),
             (unsigned long long)got, (unsigned long long)expect_bytes);
    }

    if (!rename_file(part_path, final_path)) {
        err = "cannot rename the finished download";
        return false;
    }
    if (progress) progress(got, got);
    return true;
}

} // namespace r2v
