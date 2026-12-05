#include "engine.h"
#include "common.h"
#include "image_prep.h"

#include "llama.h"
#include "mtmd.h"
#include "mtmd-helper.h"

#include <algorithm>
#include <cstring>
#include <thread>
#include <vector>

// llama.cpp's own chatter would drown the app log; keep only the important
// lines and make them visible in the log file.
static void llama_log_forward(ggml_log_level level, const char * text, void * /*user*/) {
    if (level == GGML_LOG_LEVEL_ERROR || level == GGML_LOG_LEVEL_WARN) {
        std::string t(text ? text : "");
        while (!t.empty() && (t.back() == '\n' || t.back() == '\r')) t.pop_back();
        if (!t.empty()) r2v::logf("llama: %s", t.c_str());
    }
}

namespace r2v {

struct Engine::Impl {
    llama_model * model = nullptr;
    llama_context * ctx = nullptr;
    mtmd_context * mtmd = nullptr;
    llama_sampler * sampler = nullptr;
    const llama_vocab * vocab = nullptr;
    int threads = 1;
};

static std::once_flag g_backend_once;

Engine::Engine() : impl_(new Impl) {}

Engine::~Engine() {
    unload();
    delete impl_;
}

const char * svg_prompt() { return " SVG:"; }

bool Engine::loaded() const {
    std::lock_guard<std::mutex> lock(mu_);
    return impl_->model && impl_->ctx && impl_->mtmd;
}

void Engine::unload() {
    stop_.store(true);
    std::lock_guard<std::mutex> lock(mu_);
    if (impl_->sampler) { llama_sampler_free(impl_->sampler); impl_->sampler = nullptr; }
    if (impl_->mtmd)    { mtmd_free(impl_->mtmd); impl_->mtmd = nullptr; }
    if (impl_->ctx)     { llama_free(impl_->ctx); impl_->ctx = nullptr; }
    if (impl_->model)   { llama_model_free(impl_->model); impl_->model = nullptr; }
    impl_->vocab = nullptr;
    cfg_ = EngineConfig{};
}

std::string Engine::load(const EngineConfig & cfg) {
    std::lock_guard<std::mutex> lock(mu_);
    stop_.store(false);

    if (cfg.model_path.empty()) return "No model file is selected.";
    if (cfg.mmproj_path.empty()) return "No vision projector is available.";

    if (impl_->model && cfg_.model_path == cfg.model_path && cfg_.mmproj_path == cfg.mmproj_path
        && cfg_.n_ctx == cfg.n_ctx) {
        return {}; // already loaded with the same settings
    }

    if (impl_->sampler) { llama_sampler_free(impl_->sampler); impl_->sampler = nullptr; }
    if (impl_->mtmd)    { mtmd_free(impl_->mtmd); impl_->mtmd = nullptr; }
    if (impl_->ctx)     { llama_free(impl_->ctx); impl_->ctx = nullptr; }
    if (impl_->model)   { llama_model_free(impl_->model); impl_->model = nullptr; }

    std::call_once(g_backend_once, [] {
        llama_log_set(llama_log_forward, nullptr);
        llama_backend_init();
    });

    // Generation is latency-bound, so it runs on physical cores only; the
    // vision encoder is one big batch and gains from the hyper-threads, so it
    // gets one thread per logical core.
    const int threads = cfg.n_threads > 0 ? cfg.n_threads : physical_cores();
    const int vis_threads = std::max(threads, (int)std::thread::hardware_concurrency());
    impl_->threads = threads;

    llama_model_params mparams = llama_model_default_params();
    mparams.n_gpu_layers = cfg.use_gpu ? cfg.n_gpu_layers : 0;
    // Weight repacking doubles the speed of quantized matmul on a CPU that
    // supports it. The IQ4_NL kernel crashed on the image batch with MinGW
    // before, which is why this is a switch and not a fixed true: if the crash
    // comes back, flip it off rather than guessing.
    mparams.use_extra_bufts = cfg.use_extra_bufts;

    impl_->model = llama_model_load_from_file(cfg.model_path.c_str(), mparams);
    if (!impl_->model) return "The model file could not be loaded: " + base_name(cfg.model_path);

    // A wrong architecture would load and then produce nonsense, so refuse it
    // here where the message can name the file.
    char arch[128]{};
    if (llama_model_meta_val_str(impl_->model, "general.architecture", arch, sizeof(arch)) > 0
        && std::string(arch) != "deepseek2-ocr") {
        llama_model_free(impl_->model);
        impl_->model = nullptr;
        return std::string("That is not the Unlimited-SVG text model (architecture '") + arch + "').";
    }

    llama_context_params cparams = llama_context_default_params();
    cparams.n_ctx           = (uint32_t)std::max(1024, cfg.n_ctx);
    cparams.n_batch         = 2048;
    cparams.n_ubatch        = 512;
    cparams.n_threads       = threads;
    cparams.n_threads_batch = threads;
    // The model card runs with flash attention off; the image chunk uses a
    // non-causal mask that the fast path does not handle here.
    cparams.flash_attn_type = LLAMA_FLASH_ATTN_TYPE_DISABLED;

    impl_->ctx = llama_init_from_model(impl_->model, cparams);
    if (!impl_->ctx) return "The model loaded but its context could not be created (not enough memory?).";

    mtmd_context_params vparams = mtmd_context_params_default();
    vparams.use_gpu          = cfg.use_gpu;
    vparams.print_timings    = false;
    vparams.n_threads        = vis_threads;
    vparams.flash_attn_type  = LLAMA_FLASH_ATTN_TYPE_DISABLED;
    vparams.media_marker     = mtmd_default_marker();
    vparams.warmup           = false;

    impl_->mtmd = mtmd_init_from_file(cfg.mmproj_path.c_str(), impl_->model, vparams);
    if (!impl_->mtmd) {
        return "The vision projector could not be loaded. It must be the matching "
               "mmproj-Unlimited-SVG-BF16.gguf.";
    }

    llama_sampler_chain_params sparams = llama_sampler_chain_default_params();
    impl_->sampler = llama_sampler_chain_init(sparams);
    llama_sampler_chain_add(impl_->sampler, llama_sampler_init_greedy());

    impl_->vocab = llama_model_get_vocab(impl_->model);
    cfg_ = cfg;

    logf("engine: loaded %s (ctx %d, %d threads)",
         base_name(cfg.model_path).c_str(), cfg.n_ctx, threads);
    return {};
}

// Emits only complete UTF-8 sequences: a token piece can split a multi-byte
// character, and half a character would reach the UI as a replacement glyph.
namespace {
void emit_utf8(const std::string & piece, std::string & pending, PieceFn & on_piece) {
    pending += piece;

    size_t cut = pending.size();
    size_t i = pending.size();
    size_t conts = 0;
    while (i > 0 && ((unsigned char)pending[i - 1] & 0xC0) == 0x80) { --i; ++conts; }
    if (i > 0) {
        unsigned char lead = (unsigned char)pending[i - 1];
        size_t need = lead >= 0xF0 ? 4 : (lead & 0xF0) == 0xE0 ? 3 : (lead & 0xE0) == 0xC0 ? 2 : 1;
        if (conts + 1 < need) cut = i - 1; // hold the incomplete tail back
    }

    if (cut == 0) return;
    std::string ready = pending.substr(0, cut);
    pending.erase(0, cut);
    if (!ready.empty() && on_piece) on_piece(ready);
}
} // namespace

std::string Engine::convert(const std::string & image_path, PieceFn on_piece, StageFn on_stage,
                            EngineStats & stats) {
    if (!loaded()) return "The model is not loaded.";

    stop_.store(false);
    const uint64_t t0 = now_ms();

    if (on_stage) on_stage("preparing image");
    PreparedImage img;
    std::string err;
    if (!prepare_image(image_path, img, err)) return err;

    if (on_stage) on_stage("reading the image");

    mtmd_bitmap * bitmap = mtmd_bitmap_init((uint32_t)img.width, (uint32_t)img.height, img.rgb.data());
    if (!bitmap) return "The image could not be handed to the model.";

    mtmd_input_text txt{};
    txt.text         = svg_prompt();
    txt.text_len     = strlen(svg_prompt());
    txt.add_special  = false;
    txt.parse_special = true;

    // Image first, then the prompt text — the order the model card specifies.
    mtmd_input_part ordered[2]{};
    ordered[0].bitmap = bitmap;
    ordered[1].text   = &txt;

    const mtmd_input_part * part_ptrs[2] = {&ordered[0], &ordered[1]};

    mtmd_input_chunks * chunks = mtmd_input_chunks_init();
    if (!chunks) { mtmd_bitmap_free(bitmap); return "No memory for the image chunks."; }

    int32_t rc = mtmd_tokenize_from_parts(impl_->mtmd, chunks, part_ptrs, 2, /*add_bos*/ true);
    if (rc != 0) {
        mtmd_input_chunks_free(chunks);
        mtmd_bitmap_free(bitmap);
        return "The prompt could not be tokenized (mtmd error " + std::to_string(rc) + ").";
    }

    if (on_stage) on_stage("encoding the image");

    // A fresh context state per conversion; the previous drawing must not leak
    // into the next one.
    llama_memory_clear(llama_get_memory(impl_->ctx), true);

    const int n_batch = 2048;
    llama_pos n_past = 0;
    const uint64_t t_prefill = now_ms();
    rc = mtmd_helper_eval_chunks(impl_->mtmd, impl_->ctx, chunks, 0, 0, n_batch, true, &n_past);
    stats.prefill_ms = (int64_t)(now_ms() - t_prefill);
    mtmd_input_chunks_free(chunks);
    mtmd_bitmap_free(bitmap);

    if (rc != 0) return "The image could not be evaluated by the model (error " + std::to_string(rc) + ").";

    if (on_stage) on_stage("drawing");

    std::string pending;
    stats.tokens = 0;

    llama_batch batch = llama_batch_init(1, 0, 1);
    std::string result;
    bool cancelled = false;

    for (int i = 0; i < cfg_.n_predict && !cancelled; ++i) {
        if (stop_.load()) { cancelled = true; break; }

        const llama_token id = llama_sampler_sample(impl_->sampler, impl_->ctx, -1);
        if (id < 0) break;
        if (llama_vocab_is_eog(impl_->vocab, id)) break;

        char buf[512];
        int n = llama_token_to_piece(impl_->vocab, id, buf, (int)sizeof(buf), 0, true);
        if (n > 0) {
            emit_utf8(std::string(buf, (size_t)n), pending, on_piece);
            ++stats.tokens;
        }

        batch.n_tokens = 1;
        batch.token[0] = id;
        batch.pos[0]   = n_past++;
        batch.n_seq_id[0] = 1;
        batch.seq_id[0][0] = 0;
        batch.logits[0] = 1;

        if (llama_decode(impl_->ctx, batch) != 0) {
            llama_batch_free(batch);
            return "The model stopped responding while drawing.";
        }
    }
    llama_batch_free(batch);

    if (!pending.empty() && on_piece) on_piece(pending);

    stats.ms = (int64_t)(now_ms() - t0);
    logf("engine: %d tokens in %lld ms (image+prefill %lld ms, %d threads)", stats.tokens,
         (long long)stats.ms, (long long)stats.prefill_ms, impl_->threads);

    if (cancelled) return "cancelled";
    return {};
}

} // namespace r2v
