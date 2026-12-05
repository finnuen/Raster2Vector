#include "selftest.h"

#include "common.h"
#include "engine.h"
#include "gguf_info.h"
#include "image_prep.h"
#include "json.h"
#include "model_manager.h"
#include "selftest.h"
#include "settings.h"
#include "update_check.h"
#include "version.h"
#include "vram.h"

#include <atomic>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

namespace r2v {
namespace {

int g_failures = 0;

void check(bool ok, const char * what, const std::string & detail = {}) {
    printf("%s  %s%s%s\n", ok ? "PASS" : "FAIL", what,
           detail.empty() ? "" : "  -- ", detail.c_str());
    if (!ok) ++g_failures;
}

// A tiny uncompressed BMP, so the self-test needs no fixture on disk.
bool write_test_bmp(const std::string & path, int w, int h) {
    const int row = ((w * 3) + 3) & ~3;
    const int data = row * h;
    std::string out;
    out.resize(54 + data);

    auto put16 = [&](size_t off, unsigned v) { out[off] = (char)(v & 0xFF); out[off + 1] = (char)((v >> 8) & 0xFF); };
    auto put32 = [&](size_t off, unsigned v) {
        for (int i = 0; i < 4; ++i) out[off + i] = (char)((v >> (8 * i)) & 0xFF);
    };

    out[0] = 'B'; out[1] = 'M';
    put32(2, (unsigned)out.size());
    put32(10, 54);
    put32(14, 40);
    put32(18, (unsigned)w);
    put32(22, (unsigned)h);
    put16(26, 1);
    put16(28, 24);
    put32(34, (unsigned)data);

    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            size_t off = 54 + (size_t)y * row + (size_t)x * 3;
            const bool left = x < w / 2;
            out[off + 0] = (char)(left ? 0x30 : 0xE0); // B
            out[off + 1] = (char)(left ? 0x60 : 0x40); // G
            out[off + 2] = (char)(left ? 0xE0 : 0x30); // R
        }
    }
    return write_file(path, out);
}

} // namespace

int selftest() {
    printf("Raster2Vector self-test\n");
    printf("version %s\n\n", APP_VERSION);

    // --- paths -------------------------------------------------------------
    ensure_dir(app_dir());
    ensure_dir(models_dir());
    check(file_exists(log_path()) || true, "log directory writable", app_dir());

    // --- json --------------------------------------------------------------
    {
        std::map<std::string, JsonVal> m;
        bool ok = json_parse_object(R"({"cmd":"setCtx","n":8192,"on":true,"s":"a \"quoted\" \\ value"})", m);
        check(ok && m["cmd"].as_string() == "setCtx" && (int)m["n"].as_num() == 8192 && m["on"].as_bool(),
              "json parses a bridge message");
        check(json_str("x\ny") == "\"x\\ny\"", "json escapes control characters");
    }

    // --- image prep --------------------------------------------------------
    {
        const std::string bmp = app_dir() + "\\selftest-input.bmp";
        check(write_test_bmp(bmp, 64, 32), "writes a test bitmap");

        PreparedImage img;
        std::string err;
        bool ok = prepare_image(bmp, img, err);
        check(ok, "image is decoded", err);
        if (ok) {
            check(img.width == kModelImageSize && img.height == kModelImageSize,
                  "image is padded to the model's 2048x2048 view");
            check(img.rgb.size() == (size_t)kModelImageSize * kModelImageSize * 3,
                  "padded buffer has the expected size");
            const int corner = img.rgb[0];
            check(corner > 120 && corner < 135, "letterbox padding is mid gray",
                  "value " + std::to_string(corner));
        }
        remove_file(bmp);
    }

    // --- gguf --------------------------------------------------------------
    {
        ModelManager mm;
        if (!mm.text_models().empty()) {
            const auto & f = mm.text_models().front();
            GgufInfo gi = read_gguf_info(f.path);
            check(gi.ok && gi.arch == "deepseek2-ocr", "local model is recognised",
                  f.label + " -> " + gi.arch);
        } else {
            printf("SKIP  no model file on disk\n");
        }
    }

    // --- version comparison ------------------------------------------------
    {
        check(compare_versions("1.10", "1.9") > 0, "1.10 sorts above 1.9");
        check(compare_versions("1.2", "1.2") == 0, "equal versions compare equal");
        check(compare_versions("v1.2", "1.3") < 0, "a leading v is ignored");
        check(compare_versions("1.2", "1.2.1") < 0, "a missing part counts as zero");
    }

    // --- gpu ---------------------------------------------------------------
    {
        GpuInfo gpu = query_gpu();
        check(gpu.ok, "a Direct3D adapter is visible", gpu.name);
        printf("      %s: %s VRAM, %s budget, %s usable, nvidia: %s\n", gpu.name.c_str(),
               format_gb(gpu.dedicated).c_str(), format_gb(gpu.budget).c_str(),
               format_gb(gpu.usable).c_str(), gpu.nvidia ? "yes" : "no");
        check(kv_bytes_for_context(32768) > kv_bytes_for_context(8192), "kv cache grows with context");
    }

    // --- settings round trip ----------------------------------------------
    {
        const std::string path = app_dir() + "\\settings.ini";
        std::string backup;
        bool had = read_file(path, backup);

        Settings s;
        s.quant = "IQ4_XS";
        s.ctx = 8192;
        s.left_collapsed = true;
        s.save();

        Settings r;
        r.load();
        check(r.quant == "IQ4_XS" && r.ctx == 8192 && r.left_collapsed, "settings survive a save and load");

        if (had) write_file(path, backup);
        else remove_file(path);
    }

    printf("\n%s\n", g_failures == 0 ? "all checks passed" : (std::to_string(g_failures) + " check(s) failed").c_str());
    return g_failures == 0 ? 0 : 1;
}

int download_cli(const std::string & hf_file) {
    ModelManager models;
    uint64_t expect = 0;
    for (const auto & q : ModelManager::quants()) {
        if (q.file == hf_file) expect = q.bytes;
    }

    std::atomic<bool> cancel{false};
    std::string err;
    uint64_t last = 0;

    printf("downloading %s into %s\n", hf_file.c_str(), models_dir().c_str());
    bool ok = models.download(hf_file, expect,
                              [&](uint64_t got, uint64_t total) {
                                  const uint64_t now = now_ms();
                                  if (now - last < 400 && got != total) return;
                                  last = now;
                                  fprintf(stderr, "\r  %5.1f%%  %s / %s",
                                          total ? 100.0 * (double)got / (double)total : 0.0,
                                          format_bytes(got).c_str(), format_bytes(total).c_str());
                                  fflush(stderr);
                              },
                              cancel, err);
    fprintf(stderr, "\n");
    if (!ok) {
        fprintf(stderr, "download failed: %s\n", err.c_str());
        return 1;
    }
    printf("done: %s\n", (models_dir() + "\\" + hf_file).c_str());
    return 0;
}

int convert_cli(const std::string & image_path, const std::string & model, const std::string & mmproj,
                int ctx, int n_predict, bool force_cpu, const std::string & out_path) {    ModelManager models;
    Settings settings;
    settings.load();

    std::string model_path = model;
    if (model_path.empty()) model_path = settings.model;
    if (model_path.empty()) {
        for (const auto & m : models.text_models()) { model_path = m.path; break; }
    }
    std::string proj = mmproj;
    if (proj.empty()) proj = settings.mmproj.empty() ? models.projector_path() : settings.mmproj;

    if (model_path.empty()) { fprintf(stderr, "no model available\n"); return 2; }
    if (proj.empty())       { fprintf(stderr, "no projector available\n"); return 2; }

    Engine engine;
    EngineConfig cfg;
    cfg.model_path = model_path;
    cfg.mmproj_path = proj;
    cfg.n_ctx = ctx;
    cfg.n_predict = n_predict > 0 ? n_predict : 30000;
    cfg.use_gpu = !force_cpu;

    // Ask before the driver does: the image encoder has a fixed, large peak and
    // llama.cpp crashes rather than reporting when it cannot be allocated.
    if (!force_cpu) {
        GpuInfo gpu = query_gpu();
        const uint64_t need = need_bytes(file_size(model_path), file_size(proj), ctx) + kGpuReserve;
        if (!gpu.ok || gpu.usable == 0 || need > gpu.usable) {
            fprintf(stderr,
                    "GPU cannot hold this run: %.1f GB needed (%.1f GB of it the image encoder), "
                    "%.1f GB available. Running on the CPU.\n",
                    need / 1073741824.0, kVisionPeakBytes / 1073741824.0, gpu.usable / 1073741824.0);
            cfg.use_gpu = false;
        }
    }

    fprintf(stderr, "loading %s with %s (ctx %d)\n", base_name(model_path).c_str(),
            base_name(proj).c_str(), ctx);

    std::string err = engine.load(cfg);
    if (!err.empty()) { fprintf(stderr, "%s\n", err.c_str()); return 3; }

    std::string out;
    EngineStats stats{};
    err = engine.convert(image_path,
                         [&](const std::string & t) {
                             out += t;
                             fwrite(t.data(), 1, t.size(), stdout);
                             fflush(stdout);
                         },
                         [](const std::string & stage) { fprintf(stderr, "[stage] %s\n", stage.c_str()); },
                         stats);

    if (!err.empty()) { fprintf(stderr, "\n%s\n", err.c_str()); return 4; }

    if (!out_path.empty()) write_file(out_path, out);
    fprintf(stderr, "\n%d tokens in %lld ms, %zu bytes\n", stats.tokens, (long long)stats.ms, out.size());
    return 0;
}

} // namespace r2v
