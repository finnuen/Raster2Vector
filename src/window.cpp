// The window owns the state and the order of work:
//
//   settings loaded before the window exists
//   window created before the web view
//   web view created before the UI can ask for anything
//   model loading and drawing always on a worker thread
//
// The UI never talks to the engine directly; it sends a command, and the
// answers come back as events. Generation keeps running while the window is
// minimised, which is the point of keeping it off the UI thread.
#include "window.h"

#include "common.h"
#include "engine.h"
#include "json.h"
#include "model_manager.h"
#include "resource.h"
#include "settings.h"
#include "update_check.h"
#include "version.h"
#include "vram.h"
#include "webview.h"

#include <shobjidl.h>
#include <shellapi.h>
#include <dwmapi.h>

#include <algorithm>
#include <atomic>
#include <mutex>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#pragma comment(lib, "dwmapi.lib")

namespace r2v {
namespace {

constexpr UINT WM_APP_EVENT = WM_APP + 1;   // worker -> UI, one queued event
constexpr UINT WM_APP_TEXT  = WM_APP + 2;   // worker -> UI, coalesced output
constexpr UINT_PTR TIMER_ID = 1;

const wchar_t * kWndClass = L"Raster2VectorMain";

std::vector<int> ctx_options() { return {32768, 16384, 8192, 4096}; }

struct App {
    HINSTANCE hinst = nullptr;
    HWND hwnd = nullptr;
    // WebView2 is hosted in a child window sized to the client area: given the
    // top-level window as its parent, it positions itself at the window origin
    // and the page slides up under the title bar, clipping both the header and
    // the status line at the bottom.
    HWND view_host = nullptr;
    WebViewHost webview;

    Settings settings;
    ModelManager models;
    Engine engine;
    GpuInfo gpu;

    std::string image_path;
    std::string image_url;
    std::string demo_image;    // set by --demo only

    // A dropped file arrives as base64 chunks from the page.
    std::string drop_name;
    std::string drop_buf;

    std::atomic<bool> busy{false};        // generating
    std::atomic<bool> cancel_download{false};
    std::atomic<bool> downloading{false};
    std::string download_name;
    uint64_t download_got = 0, download_total = 0;
    uint64_t drawn_chars = 0;             // only touched on the UI thread

    std::thread worker;
    std::thread net_worker;       // the launch-time version check

    std::mutex mu;
    std::vector<std::string> events;
    std::string text_buf;
    bool text_posted = false;

    // --- json helpers -------------------------------------------------------
    void post(const std::string & json) { webview.post_json(json); }

    void post_event(const std::string & json) {
        {
            std::lock_guard<std::mutex> lock(mu);
            events.push_back(json);
        }
        PostMessageW(hwnd, WM_APP_EVENT, 0, 0);
    }

    void post_text(const std::string & text) {
        bool need_post = false;
        {
            std::lock_guard<std::mutex> lock(mu);
            text_buf += text;
            if (!text_posted) { text_posted = true; need_post = true; }
        }
        if (need_post) PostMessageW(hwnd, WM_APP_TEXT, 0, 0);
    }

    void toast(const std::string & text, const char * kind = "info") {
        post_event("{\"ev\":\"toast\",\"text\":" + json_str(text) + ",\"kind\":" + json_str(kind) + "}");
    }

    // --- hardware / model arithmetic ---------------------------------------
    uint64_t projector_bytes() const {
        std::string p = projector_path();
        if (p.empty()) return 910ull * 1024 * 1024; // the packaged projector's size
        return file_size(p);
    }

    std::string projector_path() const {
        if (!settings.mmproj.empty() && file_exists(settings.mmproj)) return settings.mmproj;
        return models.projector_path();
    }

    std::string selected_model_path() const {
        if (!settings.model.empty() && file_exists(settings.model)) return settings.model;
        if (!settings.quant.empty()) {
            std::string p = models.path_for_quant(settings.quant);
            if (!p.empty() && file_exists(p)) return p;
        }
        if (!models.text_models().empty()) return models.text_models().front().path;
        return {};
    }

    uint64_t selected_model_bytes() const {
        std::string p = selected_model_path();
        return p.empty() ? 0 : file_size(p);
    }

    bool gpu_present() const {
#if defined(R2V_NVIDIA_ONLY)
        return gpu.ok && gpu.nvidia && gpu.usable > 0;
#else
        return gpu.ok && gpu.usable > 0;
#endif
    }

    bool runnable() const { return settings.cpu_mode || gpu_present(); }

    bool fits(uint64_t model_bytes, int ctx) const {
        // CPU mode does not consult VRAM: the model lives in system memory.
        if (settings.cpu_mode) return true;
        if (!gpu_present()) return false;
        return need_bytes(model_bytes, projector_bytes(), ctx) + kGpuReserve <= gpu.usable;
    }

    int auto_ctx(uint64_t model_bytes) const {
        if (!gpu_present()) return 8192;
        // CPU mode: plenty of RAM, but a long context only slows the CPU down.
        if (settings.cpu_mode) return 16384;
        for (int c : ctx_options()) if (fits(model_bytes, c)) return c;
        return ctx_options().back();
    }

    int resolved_ctx() const {
        if (settings.ctx > 0) return settings.ctx;
        uint64_t m = selected_model_bytes();
        if (m == 0 && !ModelManager::quants().empty()) m = ModelManager::quants().front().bytes;
        return auto_ctx(m);
    }

    // --- state -------------------------------------------------------------
    std::string state_json() const {
        std::ostringstream o;
        o << "{\"ev\":\"state\"";
        o << ",\"version\":" << json_str(APP_VERSION);
        o << ",\"gpu\":{\"ok\":" << (gpu.ok ? "true" : "false")
          << ",\"nvidia\":" << (gpu.nvidia ? "true" : "false")
          << ",\"usable_now\":" << (gpu_present() ? "true" : "false")
          << ",\"cpu_mode\":" << (settings.cpu_mode ? "true" : "false")
          << ",\"runnable\":" << (runnable() ? "true" : "false")
          << ",\"vision_peak\":" << kVisionPeakBytes
          << ",\"backend\":" << json_str(R2V_BACKEND)
          << ",\"name\":" << json_str(gpu.name)
          << ",\"dedicated\":" << gpu.dedicated
          << ",\"budget\":" << gpu.budget
          << ",\"usable\":" << gpu.usable
          << ",\"free\":" << gpu.free_bytes
          << ",\"error\":" << json_str(gpu.error) << "}";

        const int ctx = resolved_ctx();
        o << ",\"ctx\":" << ctx;
        o << ",\"ctx_pref\":" << settings.ctx;
        o << ",\"quant\":" << json_str(settings.quant);
        o << ",\"model\":" << json_str(selected_model_path());
        o << ",\"busy\":" << (busy.load() ? "true" : "false");
        o << ",\"collapsed\":" << (settings.left_collapsed ? "true" : "false");
        o << ",\"downloading\":" << (downloading.load() ? "true" : "false");
        o << ",\"download\":" << json_str(download_name);

        const std::string proj = projector_path();
        o << ",\"projector\":{\"have\":" << (proj.empty() ? "false" : "true")
          << ",\"path\":" << json_str(proj)
          << ",\"bytes\":" << projector_bytes() << "}";

        // Which context lengths fit the currently selected model, so the sheet
        // can disable the ones that would be refused at Start.
        const uint64_t sel = selected_model_bytes();
        o << ",\"ctx_fit\":[";
        bool first_ctx = true;
        for (int c : ctx_options()) {
            if (!first_ctx) o << ",";
            first_ctx = false;
            o << "{\"n\":" << c << ",\"fits\":" << (fits(sel, c) ? "true" : "false") << "}";
        }
        o << "]";

        o << ",\"quants\":[";
        bool first = true;
        for (const auto & q : ModelManager::quants()) {
            std::string path = models.path_for_quant(q.id);
            bool have = !path.empty() && file_exists(path);
            uint64_t bytes = have ? file_size(path) : q.bytes;
            if (!first) o << ",";
            first = false;
            o << "{\"id\":" << json_str(q.id)
              << ",\"file\":" << json_str(q.file)
              << ",\"note\":" << json_str(q.note)
              << ",\"bytes\":" << bytes
              << ",\"have\":" << (have ? "true" : "false")
              << ",\"need\":" << need_bytes(bytes, projector_bytes(), ctx)
              << ",\"fits\":" << (fits(bytes, ctx) ? "true" : "false")
              << ",\"selected\":" << (settings.quant == q.id ? "true" : "false")
              << ",\"path\":" << json_str(path) << "}";
        }
        o << "]";

        o << ",\"extra\":[";
        first = true;
        for (const auto & m : models.text_models()) {
            bool known = false;
            for (const auto & q : ModelManager::quants()) {
                if (lower(base_name(m.path)) == lower(q.file)) { known = true; break; }
            }
            if (known) continue; // already listed as a quant
            if (!first) o << ",";
            first = false;
            o << "{\"label\":" << json_str(m.label)
              << ",\"path\":" << json_str(m.path)
              << ",\"bytes\":" << m.bytes
              << ",\"need\":" << need_bytes(m.bytes, projector_bytes(), ctx)
              << ",\"fits\":" << (fits(m.bytes, ctx) ? "true" : "false")
              << ",\"selected\":" << (settings.model == m.path ? "true" : "false") << "}";
        }
        o << "]}";
        return o.str();
    }

    void send_state() { post(state_json()); }

    // --- image -------------------------------------------------------------
    // The native drop chain never reaches this window: WebView2's Chromium
    // windows keep their own drag target above it. A dropped file therefore
    // comes in through the page as bytes (see finish_drop), and this path stays
    // only for the main window's header area.
    void set_image(const std::string & path, const std::string & display_name = {}) {
        const std::string ext = lower(path.substr(path.find_last_of('.') + 1));
        static const char * allowed[] = {"png", "jpg", "jpeg", "webp", "bmp", "gif", "tga"};
        bool ok_ext = false;
        for (const char * e : allowed) if (ext == e) ok_ext = true;
        if (!ok_ext) { toast("That file type is not an image this app can read.", "error"); return; }

        if (file_size(path) > 64ull * 1024 * 1024) {
            toast("That image is larger than 64 MB.", "error");
            return;
        }

        std::string bytes;
        if (!read_file(path, bytes) || bytes.empty()) {
            toast("The image could not be read.", "error");
            return;
        }

        // The page is served from the UI folder, so the preview is served from
        // there too: a multi-megabyte photo should not travel through the
        // message bridge.
        const std::string target = ui_dir() + "\\input." + ext;
        if (!write_file(target, bytes)) { toast("The image could not be staged for preview.", "error"); return; }

        image_path = path;
        image_url = "https://raster2vector.local/input." + ext + "?t=" + std::to_string(now_ms());

        const std::string shown = display_name.empty() ? base_name(path) : display_name;
        std::ostringstream o;
        o << "{\"ev\":\"image\",\"name\":" << json_str(shown)
          << ",\"path\":" << json_str(path)
          << ",\"url\":" << json_str(image_url) << "}";
        post(o.str());
        logf("app: image %s", path.c_str());
    }

    // A file dropped on the page, handed over as bytes.
    void finish_drop() {
        const std::string name = base_name(drop_name);
        std::string bytes;
        bytes.swap(drop_buf);
        if (name.empty() || bytes.empty()) { toast("That file could not be read.", "error"); return; }

        const std::string ext = lower(name.substr(name.find_last_of('.') + 1));

        if (ext == "gguf") {
            ensure_dir(models_dir());
            const std::string target = models_dir() + "\\" + name;
            if (!write_file(target, bytes)) { toast("Cannot write into the models folder.", "error"); return; }
            std::string err;
            if (!models.add_file(target, err)) { toast(err, "error"); remove_file(target); return; }
            settings.load();
            models.scan();
            toast("Model registered: " + name, "ok");
            send_state();
            return;
        }

        ensure_dir(ui_dir());
        const std::string target = ui_dir() + "\\dropped." + ext;
        if (!write_file(target, bytes)) { toast("The dropped file could not be written.", "error"); return; }
        set_image(target, name);
    }

    // --- commands ----------------------------------------------------------
    void handle(const std::string & raw) {
        std::map<std::string, JsonVal> m;
        if (!json_parse_object(raw, m)) { logf("bridge: bad message"); return; }
        const std::string cmd = m["cmd"].as_string();

        // The page hands over a dropped file as bytes, in chunks. The native
        // WM_DROPFILES path cannot be relied on: WebView2's Chromium windows sit
        // above the host and keep their own drop target even when external drop
        // is switched off.
        if (cmd == "dropBegin") {
            drop_name = m["name"].as_string();
            drop_buf.clear();
            return;
        }
        if (cmd == "dropChunk") {
            base64_decode(m["data"].as_string(), drop_buf);
            return;
        }
        if (cmd == "dropEnd") {
            finish_drop();
            return;
        }
        if (cmd == "ready") {
            send_state();
            if (!image_path.empty()) {
                std::ostringstream o;
                o << "{\"ev\":\"image\",\"name\":" << json_str(base_name(image_path))
                  << ",\"path\":" << json_str(image_path)
                  << ",\"url\":" << json_str(image_url + "&r=" + std::to_string(now_ms())) << "}";
                post(o.str());
            }
            if (!demo_image.empty() && !busy.load()) {
                std::string path = demo_image;
                demo_image.clear();
                set_image(path);
                start_generation();
            }
            start_update_check(false);
            return;
        }
        if (cmd == "chooseImage")    { choose_image(); return; }
        if (cmd == "checkUpdate")    { start_update_check(true); return; }
        if (cmd == "openUrl") {
            const std::string url = m["url"].as_string();
            // Only the project's own release pages; the page is not trusted to
            // name any address it likes.
            if (url.rfind("https://github.com/finnuen/Raster2Vector/", 0) == 0) {
                ShellExecuteW(hwnd, L"open", widen(url).c_str(), nullptr, nullptr, SW_SHOWNORMAL);
            }
            return;
        }
        if (cmd == "setQuant")       { select_quant(m["id"].as_string()); return; }
        if (cmd == "setModel")       { select_model(m["path"].as_string()); return; }
        if (cmd == "setCtx")         { settings.ctx = (int)m["n"].as_num(); settings.save(); send_state(); return; }
        if (cmd == "setCpuMode") {
            if (busy.load()) { toast("Let the current drawing finish first.", "error"); return; }
            settings.cpu_mode = m["on"].as_bool();
            settings.save();
            // Freeing a loaded model takes a moment, so it happens off the UI
            // thread like every other long job.
            if (worker.joinable()) worker.join();
            worker = std::thread([this] {
                engine.unload();
                post_event("{\"ev\":\"_state\"}");
            });
            return;
        }
        if (cmd == "start")          { start_generation(); return; }
        if (cmd == "stop")           { engine.stop(); return; }
        if (cmd == "download")       { start_download(m["file"].as_string(), (uint64_t)m["bytes"].as_num()); return; }
        if (cmd == "cancelDownload") { cancel_download.store(true); return; }
        if (cmd == "refreshSizes")   { refresh_sizes(); return; }
        if (cmd == "addModel")       { add_model(); return; }
        if (cmd == "openModels")     { ShellExecuteW(hwnd, L"open", widen(models_dir()).c_str(), nullptr, nullptr, SW_SHOWNORMAL); return; }
        if (cmd == "openRepo")       { ShellExecuteW(hwnd, L"open", widen(ModelManager::repo_url()).c_str(), nullptr, nullptr, SW_SHOWNORMAL); return; }
        if (cmd == "saveSvg")        { save_svg(m["text"].as_string()); return; }
        if (cmd == "setCollapsed")   { settings.left_collapsed = m["on"].as_bool(); settings.save(); return; }
        if (cmd == "log")            { logf("ui: %s", m["text"].as_string().c_str()); return; }

        logf("bridge: unknown command '%s'", cmd.c_str());
    }

    void start_update_check(bool user_asked) {
        if (net_worker.joinable()) net_worker.join();
        net_worker = std::thread([this, user_asked] {
            std::string tag, url;
            if (!check_for_update(tag, url)) {
                // Silence is correct for a launch check: a plane, a firewall and
                // a GitHub outage all look the same from here.
                if (user_asked) {
                    post_event("{\"ev\":\"toast\",\"kind\":\"error\",\"text\":" +
                               json_str("Could not reach the release page.") + "}");
                }
                return;
            }

            if (compare_versions(tag, APP_VERSION) > 0) {
                post_event("{\"ev\":\"update\",\"latest\":" + json_str(tag) +
                           ",\"url\":" + json_str(url) + "}");
            } else if (user_asked) {
                post_event("{\"ev\":\"toast\",\"kind\":\"ok\",\"text\":" +
                           json_str(std::string("This is the newest version (") + APP_VERSION + ").") + "}");
            }
        });
    }

    void choose_image() {
        COMDLG_FILTERSPEC filters[] = {
            {L"Images", L"*.png;*.jpg;*.jpeg;*.webp;*.bmp;*.gif;*.tga"},
            {L"All files", L"*.*"},
        };
        std::string path;
        if (pick_open(L"Choose an image to convert", filters, 2, settings.last_image_dir, path)) {
            settings.last_image_dir = dir_name(path);
            settings.save();
            set_image(path);
        }
    }

    void select_quant(const std::string & id) {
        for (const auto & q : ModelManager::quants()) {
            if (q.id != id) continue;
            std::string path = models.path_for_quant(id);
            if (path.empty() || !file_exists(path)) { toast("That quant has not been downloaded yet.", "error"); return; }
            settings.quant = id;
            settings.model = path;
            settings.save();
            send_state();
            return;
        }
    }

    void select_model(const std::string & path) {
        if (path.empty() || !file_exists(path)) return;
        settings.model = path;
        settings.quant.clear();
        for (const auto & q : ModelManager::quants()) {
            if (lower(base_name(path)) == lower(q.file)) settings.quant = q.id;
        }
        settings.save();
        send_state();
    }

    void add_model() {
        COMDLG_FILTERSPEC filters[] = {{L"GGUF model or projector", L"*.gguf"}};
        std::string path;
        if (!pick_open(L"Add a model file", filters, 1, models_dir(), path)) return;

        std::string err;
        if (!models.add_file(path, err)) { toast(err, "error"); return; }

        // Re-read settings so the newly saved paths are visible here.
        settings.load();
        models.scan();
        toast("Model registered: " + base_name(path), "ok");
        send_state();
    }

    void refresh_sizes() {
        toast("Checking the repository…");
        if (worker.joinable()) worker.join();
        worker = std::thread([this] {
            int checked = 0, differ = 0;
            for (const auto & q : ModelManager::quants()) {
                uint64_t n = ModelManager::remote_size(q.file);
                if (!n) continue;
                ++checked;
                if (n != q.bytes) {
                    ++differ;
                    logf("repo: %s is %llu bytes, the table says %llu", q.file.c_str(),
                         (unsigned long long)n, (unsigned long long)q.bytes);
                }
            }
            std::string msg;
            if (checked == 0) {
                msg = "Cannot reach the repository.";
            } else if (differ == 0) {
                msg = "All " + std::to_string(checked) + " files match the repository.";
            } else {
                msg = std::to_string(differ) + " of " + std::to_string(checked)
                    + " files differ from the table; sizes are logged.";
            }
            post_event("{\"ev\":\"toast\",\"kind\":" + json_str(checked ? "ok" : "error")
                       + ",\"text\":" + json_str(msg) + "}");
        });
    }

    void start_download(const std::string & file, uint64_t bytes) {
        if (downloading.load()) { toast("A download is already running."); return; }
        if (file.empty()) return;
        if (worker.joinable()) worker.join();

        downloading.store(true);
        cancel_download.store(false);
        download_name = file;
        download_got = 0;
        download_total = bytes;

        std::string expect_err;
        worker = std::thread([this, file, bytes] {
            std::string err;
            auto progress = [this](uint64_t got, uint64_t total) {
                download_got = got;
                download_total = total;
                std::ostringstream o;
                o << "{\"ev\":\"progress\",\"file\":" << json_str(download_name)
                  << ",\"got\":" << got << ",\"total\":" << total << "}";
                post_event(o.str());
            };
            bool ok = models.download(file, bytes, progress, cancel_download, err);
            downloading.store(false);
            if (ok) {
                models.scan();
                // Select it straight away: downloading a quant is a statement
                // of intent to use it.
                for (const auto & q : ModelManager::quants()) {
                    if (q.file == file) {
                        settings.quant = q.id;
                        settings.model = models.path_for_quant(q.id);
                        settings.save();
                        break;
                    }
                }
                post_event("{\"ev\":\"downloaded\",\"ok\":true,\"file\":" + json_str(file) + "}");
                post_event("{\"ev\":\"_state\"}");
            } else if (err == "cancelled") {
                post_event("{\"ev\":\"downloaded\",\"ok\":false,\"cancelled\":true}");
                post_event("{\"ev\":\"_state\"}");
            } else {
                post_event("{\"ev\":\"downloaded\",\"ok\":false,\"error\":" + json_str(err) + "}");
                post_event("{\"ev\":\"_state\"}");
            }
        });
    }

    void start_generation() {
        if (busy.load()) return;

        if (image_path.empty()) { toast("Drop an image first.", "error"); return; }
        if (!settings.cpu_mode && !gpu_present()) {
            const std::string backend = R2V_BACKEND;
            toast(gpu.ok ? "This build needs " + std::string(backend == "cuda" ? "an NVIDIA GPU" : "a GPU")
                               + " with enough memory. The machine has " + gpu.name + "."
                         : "No usable GPU was found: " + gpu.error,
                  "error");
            return;
        }

        const std::string model = selected_model_path();
        if (model.empty()) {
            toast("No model is ready. Download a quant or add a model file.", "error");
            post_event("{\"ev\":\"needModel\"}");
            return;
        }
        const std::string proj = projector_path();
        if (proj.empty()) {
            toast("The vision projector is missing. Download it first.", "error");
            post_event("{\"ev\":\"needModel\"}");
            return;
        }

        const int ctx = resolved_ctx();
        const uint64_t mbytes = file_size(model);
        const uint64_t pbytes = file_size(proj);
        if (!settings.cpu_mode && !fits(mbytes, ctx)) {
            std::ostringstream o;
            o << "This cannot fit on the GPU: " << format_gb(need_bytes(mbytes, pbytes, ctx) + kGpuReserve)
              << " needed at " << ctx << " context, of which " << format_gb(kVisionPeakBytes)
              << " is the image encoder alone, and this GPU allows " << format_gb(gpu.usable)
              << ". Switch on CPU mode to draw anyway.";
            toast(o.str(), "error");
            post_event("{\"ev\":\"needModel\"}");
            return;
        }

        if (worker.joinable()) worker.join();

        busy.store(true);
        engine.stop(); // clears any stale stop request

        EngineConfig cfg;
        cfg.model_path = model;
        cfg.mmproj_path = proj;
        cfg.n_ctx = ctx;
        cfg.n_predict = 30000;
        cfg.n_threads = 0;
        cfg.n_gpu_layers = 999;
        cfg.use_gpu = !settings.cpu_mode;

        send_state();

        worker = std::thread([this, cfg] {
            auto stage = [this](const std::string & s) {
                post_event("{\"ev\":\"stage\",\"text\":" + json_str(s) + "}");
            };
            stage("loading model");

            std::string err = engine.load(cfg);
            EngineStats stats{};
            if (err.empty()) {
                err = engine.convert(image_path,
                                     [this](const std::string & t) { post_text(t); },
                                     stage, stats);
            }

            busy.store(false);
            std::ostringstream o;
            o << "{\"ev\":\"done\",\"ok\":" << (err.empty() ? "true" : "false")
              << ",\"error\":" << json_str(err)
              << ",\"cancelled\":" << (err == "cancelled" ? "true" : "false")
              << ",\"tokens\":" << stats.tokens
              << ",\"ms\":" << stats.ms
              << ",\"prefill_ms\":" << stats.prefill_ms << "}";
            post_event(o.str());
            post_event("{\"ev\":\"_state\"}");
        });
    }

    void save_svg(const std::string & text) {
        if (text.empty()) { toast("Nothing has been drawn yet.", "error"); return; }

        std::string suggested = "drawing.svg";
        if (!image_path.empty()) suggested = base_name(image_path) + ".svg";

        COMDLG_FILTERSPEC filters[] = {{L"SVG drawing", L"*.svg"}};
        std::string path;
        if (!pick_save(L"Save the SVG", filters, 1, suggested, path)) return;

        if (write_file(path, text)) toast("Saved " + base_name(path), "ok");
        else toast("Could not write " + path, "error");
    }

    // --- dialogs -----------------------------------------------------------
    static bool pick_open(const wchar_t * title, const COMDLG_FILTERSPEC * filters, UINT nfilters,
                          const std::string & start_dir, std::string & out) {
        IFileOpenDialog * dlg = nullptr;
        if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_ALL, IID_PPV_ARGS(&dlg)))) return false;

        DWORD opts = 0;
        dlg->GetOptions(&opts);
        dlg->SetOptions(opts | FOS_FORCEFILESYSTEM | FOS_FILEMUSTEXIST | FOS_PATHMUSTEXIST);
        dlg->SetTitle(title);
        dlg->SetFileTypes(nfilters, filters);

        if (!start_dir.empty() && file_exists(start_dir)) {
            IShellItem * item = nullptr;
            if (SUCCEEDED(SHCreateItemFromParsingName(widen(start_dir).c_str(), nullptr, IID_PPV_ARGS(&item)))) {
                dlg->SetFolder(item);
                item->Release();
            }
        }

        bool ok = false;
        if (SUCCEEDED(dlg->Show(nullptr))) {
            IShellItem * item = nullptr;
            if (SUCCEEDED(dlg->GetResult(&item))) {
                PWSTR wide = nullptr;
                if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &wide)) && wide) {
                    out = narrow(wide);
                    CoTaskMemFree(wide);
                    ok = true;
                }
                item->Release();
            }
        }
        dlg->Release();
        return ok;
    }

    static bool pick_save(const wchar_t * title, const COMDLG_FILTERSPEC * filters, UINT nfilters,
                          const std::string & suggested, std::string & out) {
        IFileSaveDialog * dlg = nullptr;
        if (FAILED(CoCreateInstance(CLSID_FileSaveDialog, nullptr, CLSCTX_ALL, IID_PPV_ARGS(&dlg)))) return false;

        DWORD opts = 0;
        dlg->GetOptions(&opts);
        dlg->SetOptions(opts | FOS_FORCEFILESYSTEM | FOS_OVERWRITEPROMPT);
        dlg->SetTitle(title);
        dlg->SetFileTypes(nfilters, filters);
        dlg->SetDefaultExtension(L"svg");
        dlg->SetFileName(widen(suggested).c_str());

        bool ok = false;
        if (SUCCEEDED(dlg->Show(nullptr))) {
            IShellItem * item = nullptr;
            if (SUCCEEDED(dlg->GetResult(&item))) {
                PWSTR wide = nullptr;
                if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &wide)) && wide) {
                    out = narrow(wide);
                    CoTaskMemFree(wide);
                    ok = true;
                }
                item->Release();
            }
        }
        dlg->Release();
        return ok;
    }

    // --- window plumbing ---------------------------------------------------
    void handle_drop_handle(HDROP drop) {
        UINT count = DragQueryFileW(drop, 0xFFFFFFFF, nullptr, 0);
        if (count > 0) {
            wchar_t path[MAX_PATH * 2]{};
            if (DragQueryFileW(drop, 0, path, (UINT)std::size(path))) {
                std::string p = narrow(path);
                if (lower(p).size() > 5 && lower(p).substr(lower(p).size() - 5) == ".gguf") {
                    std::string err;
                    if (!models.add_file(p, err)) toast(err, "error");
                    else {
                        settings.load();
                        models.scan();
                        toast("Model registered: " + base_name(p), "ok");
                        send_state();
                    }
                } else {
                    set_image(p);
                }
            }
        }
        DragFinish(drop);
        SetForegroundWindow(hwnd);
    }

    void on_close() {
        if (busy.load()) {
            if (MessageBoxW(hwnd, L"A drawing is still running. Quit anyway?", L"Raster2Vector",
                            MB_ICONQUESTION | MB_YESNO) != IDYES) {
                return;
            }
            engine.stop();
        }
        DestroyWindow(hwnd);
    }

    void save_window_state() {
        WINDOWPLACEMENT wp{};
        wp.length = sizeof(wp);
        if (GetWindowPlacement(hwnd, &wp)) {
            settings.win_x = wp.rcNormalPosition.left;
            settings.win_y = wp.rcNormalPosition.top;
            settings.win_w = wp.rcNormalPosition.right - wp.rcNormalPosition.left;
            settings.win_h = wp.rcNormalPosition.bottom - wp.rcNormalPosition.top;
        }
        settings.save();
    }

    void shutdown() {
        engine.stop();
        if (worker.joinable()) worker.join();
        if (net_worker.joinable()) net_worker.join();
        engine.unload();
        save_window_state();
        PostQuitMessage(0);
    }
};

App * g_app = nullptr;

// The WebView's host covers the whole client area, so it is the window a file
// actually lands on. It gets its own drop handling; without this, dropping an
// image does nothing at all.
WNDPROC g_host_proc_old = nullptr;

LRESULT CALLBACK host_wnd_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_DROPFILES && g_app) {
        g_app->handle_drop_handle((HDROP)wp);
        return 0;
    }
    return CallWindowProcW(g_host_proc_old, hwnd, msg, wp, lp);
}

LRESULT CALLBACK wnd_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    App * app = g_app;

    switch (msg) {
        case WM_CREATE:
            return 0;

        case WM_SIZE:
            if (app && app->view_host) {
                MoveWindow(app->view_host, 0, 0, LOWORD(lp), HIWORD(lp), TRUE);
                app->webview.resize();
            }
            return 0;

        case WM_CTLCOLORSTATIC:
            // The WebView host is a STATIC child; without this it flashes white
            // before the page paints.
            SetBkColor((HDC)wp, RGB(0x14, 0x16, 0x1a));
            return (LRESULT)GetStockObject(BLACK_BRUSH);

        case WM_GETMINMAXINFO: {
            auto * mmi = (MINMAXINFO *)lp;
            mmi->ptMinTrackSize.x = 900;
            mmi->ptMinTrackSize.y = 620;
            return 0;
        }

        case WM_TIMER:
            if (wp == TIMER_ID && app) {
                // Redraw the title bar after the theme flips.
                BOOL dark = TRUE;
                DwmSetWindowAttribute(hwnd, 20, &dark, sizeof(dark));
            }
            return 0;

        case WM_APP_EVENT:
            if (app) {
                std::vector<std::string> batch;
                {
                    std::lock_guard<std::mutex> lock(app->mu);
                    batch.swap(app->events);
                }
                for (const auto & e : batch) {
                    // A worker never reads app state; it asks the UI thread to
                    // build and send the state instead.
                    if (e == "{\"ev\":\"_state\"}") {
                        app->send_state();
                    } else {
                        // The title bar is the only progress a minimised window
                        // has, so it carries the running character count.
                        if (e.rfind("{\"ev\":\"done\"", 0) == 0) {
                            app->drawn_chars = 0;
                            SetWindowTextW(hwnd, L"Raster2Vector");
                        }
                        app->post(e);
                    }
                }
            }
            return 0;

        case WM_APP_TEXT:
            if (app) {
                std::string text;
                {
                    std::lock_guard<std::mutex> lock(app->mu);
                    text.swap(app->text_buf);
                    app->text_posted = false;
                }
                if (!text.empty()) {
                    app->drawn_chars += text.size();
                    wchar_t title[96];
                    swprintf(title, std::size(title), L"Raster2Vector — drawing (%llu KB)",
                             (unsigned long long)(app->drawn_chars / 1024));
                    SetWindowTextW(hwnd, title);
                    app->post("{\"ev\":\"piece\",\"text\":" + json_str(text) + "}");
                }
            }
            return 0;

        case WM_DROPFILES:
            if (app) app->handle_drop_handle((HDROP)wp);
            return 0;

        case WM_CLOSE:
            if (app) app->on_close();
            return 0;

        case WM_DESTROY:
            if (app) {
                KillTimer(hwnd, TIMER_ID);
                app->shutdown();
            }
            return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

} // namespace

int run(HINSTANCE instance, int show_cmd, const std::string & demo_image) {
    App app;
    g_app = &app;
    app.hinst = instance;
    app.demo_image = demo_image;
    app.settings.load();
    app.models.scan();
    app.gpu = query_gpu();

    // Plug and play: if model files are already on disk, adopt them instead of
    // making the user pick. The smallest known quant wins, because it is the
    // one most likely to fit.
    if (app.settings.model.empty() || !file_exists(app.settings.model)) {
        for (const auto & q : ModelManager::quants()) {
            const std::string path = app.models.path_for_quant(q.id);
            if (!path.empty() && file_exists(path)) {
                app.settings.quant = q.id;
                app.settings.model = path;
                app.settings.save();
                logf("app: adopting model %s", q.id.c_str());
                break;
            }
        }
        if (app.settings.model.empty() && !app.models.text_models().empty()) {
            app.settings.model = app.models.text_models().front().path;
            app.settings.save();
            logf("app: adopting model %s", app.settings.model.c_str());
        }
    }
    if (app.settings.mmproj.empty() || !file_exists(app.settings.mmproj)) {
        const std::string proj = app.models.projector_path();
        if (!proj.empty()) {
            app.settings.mmproj = proj;
            app.settings.save();
            logf("app: adopting projector");
        }
    }

    // If nothing fits the GPU, CPU mode is the only way this machine can draw:
    // turn it on rather than leaving a window where every quant is dimmed and
    // the reason is buried in the model sheet.
    if (!app.settings.cpu_mode && app.settings.model != "") {
        const uint64_t mbytes = app.selected_model_bytes();
        if (mbytes && !app.fits(mbytes, app.auto_ctx(mbytes))) {
            app.settings.cpu_mode = true;
            app.settings.save();
            logf("app: no quant fits this GPU (%s usable, %.1f GB needed) - CPU mode",
                 format_gb(app.gpu.usable).c_str(),
                 need_bytes(mbytes, app.projector_bytes(), app.auto_ctx(mbytes)) / 1073741824.0);
        }
    }

    logf("app: start %s", APP_VERSION);
    logf("app: gpu %s (%s), budget %llu MB", app.gpu.name.c_str(),
         app.gpu.nvidia ? "nvidia" : "not nvidia", (unsigned long long)(app.gpu.budget / 1048576));
    logf("app: models %s", models_dir().c_str());

    WNDCLASSEXW wc{};
    wc.cbSize        = sizeof(wc);
    wc.style         = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc   = wnd_proc;
    wc.hInstance     = instance;
    wc.hCursor       = LoadCursorW(nullptr, IDC_ARROW);
    wc.hbrBackground = CreateSolidBrush(RGB(0x14, 0x16, 0x1a));
    wc.hIcon         = LoadIconW(instance, MAKEINTRESOURCEW(IDI_APPICON));
    wc.hIconSm       = wc.hIcon;
    wc.lpszClassName = kWndClass;
    if (!RegisterClassExW(&wc)) {
        logf("window: RegisterClassEx failed %lu", GetLastError());
        return 1;
    }

    // kNoPos is this app's "never placed" marker; the window API wants
    // CW_USEDEFAULT, which is a different constant.
    const int wx = app.settings.win_x == kNoPos ? CW_USEDEFAULT : app.settings.win_x;
    const int wy = app.settings.win_y == kNoPos ? CW_USEDEFAULT : app.settings.win_y;

    HWND hwnd = CreateWindowExW(0, kWndClass, L"Raster2Vector", WS_OVERLAPPEDWINDOW,
                               wx, wy,
                               app.settings.win_w, app.settings.win_h,
                               nullptr, nullptr, instance, nullptr);
    if (!hwnd) {
        logf("window: CreateWindowEx failed %lu", GetLastError());
        return 1;
    }
    app.hwnd = hwnd;

    BOOL dark = TRUE;
    DwmSetWindowAttribute(hwnd, 20, &dark, sizeof(dark));

    DragAcceptFiles(hwnd, TRUE);
    SetTimer(hwnd, TIMER_ID, 4000, nullptr);

    // The child that actually hosts the browser; it tracks the client area.
    RECT client{};
    GetClientRect(hwnd, &client);
    app.view_host = CreateWindowExW(0, L"STATIC", L"", WS_CHILD | WS_VISIBLE | WS_CLIPCHILDREN,
                                    0, 0, client.right, client.bottom, hwnd, nullptr, instance, nullptr);
    if (!app.view_host) {
        logf("window: could not create the web view host");
        return 1;
    }
    g_host_proc_old = (WNDPROC)SetWindowLongPtrW(app.view_host, GWLP_WNDPROC, (LONG_PTR)host_wnd_proc);
    DragAcceptFiles(app.view_host, TRUE);

    std::string err;
    if (!app.webview.create(app.view_host, [&app](const std::string & msg) { app.handle(msg); }, err)) {
        logf("webview: %s", err.c_str());
        MessageBoxW(hwnd, widen(err).c_str(), L"Raster2Vector", MB_ICONERROR);
        return 1;
    }

    // A caller that was itself started hidden passes SW_HIDE, which would
    // create a window nobody can see; only an explicit maximise or minimise is
    // honoured, everything else is shown normally.
    const int show = (show_cmd == SW_SHOWMAXIMIZED || show_cmd == SW_SHOWMINIMIZED)
                         ? show_cmd
                         : SW_SHOWNORMAL;
    ShowWindow(hwnd, show);
    UpdateWindow(hwnd);

    MSG msg{};
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    g_app = nullptr;
    return (int)msg.wParam;
}

} // namespace r2v
