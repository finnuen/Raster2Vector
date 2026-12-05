// The narrow seam between the window and the model. The window calls into the
// engine; the engine never calls the window. Everything here runs on a worker
// thread, so the UI can stay live and the window can be minimised mid-run.
#pragma once

#include <atomic>
#include <cstdint>
#include <functional>
#include <mutex>
#include <string>

namespace r2v {

struct EngineConfig {
    std::string model_path;
    std::string mmproj_path;
    int n_ctx = 32768;
    int n_predict = 30000;
    int n_threads = 0;        // 0 = leave it to llama.cpp
    int n_gpu_layers = 999;
    // False when the machine cannot hold the vision encoder on the GPU; the
    // text model and the projector are then computed on the CPU as well.
    bool use_gpu = true;
    // CPU weight repacking; see the note where the model is loaded.
    bool use_extra_bufts = true;
};

struct EngineStats {
    int tokens = 0;
    int64_t ms = 0;          // whole run
    int64_t prefill_ms = 0;  // image encode + prompt prefill, the fixed cost
};

using PieceFn  = std::function<void(const std::string & text)>;
using StageFn  = std::function<void(const std::string & stage)>;

class Engine {
public:
    Engine();
    ~Engine();

    // Empty string on success; otherwise a message fit to show the user.
    std::string load(const EngineConfig & cfg);
    void unload();
    bool loaded() const;
    const EngineConfig & config() const { return cfg_; }

    // Prepares the image, feeds it with the model's prompt, then streams the
    // generated SVG text through on_piece(). Returns "" or an error message;
    // "cancelled" when stop() was called.
    std::string convert(const std::string & image_path, PieceFn on_piece, StageFn on_stage,
                        EngineStats & stats);

    void stop() { stop_.store(true); }
    bool stopping() const { return stop_.load(); }

private:
    struct Impl;

    mutable std::mutex mu_;
    Impl * impl_ = nullptr;
    EngineConfig cfg_{};
    std::atomic<bool> stop_{false};
};

// Prompt the model expects: the image first, then this text. The model card
// documents the leading space as significant, so it is not a typo.
const char * svg_prompt();

} // namespace r2v
