// Knows the one model this app supports, finds what is already on disk, and
// downloads the rest from the same Hugging Face repository the app was built
// against. There is no "any GGUF" mode: a file is accepted only if its
// architecture matches, so a wrong model cannot reach the engine.
#pragma once

#include <atomic>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace r2v {

struct Quant {
    std::string id;       // "IQ4_XS"
    std::string file;     // "Unlimited-SVG-IQ4_XS.gguf"
    uint64_t    bytes;    // nominal size from the model card
    std::string note;
};

struct LocalFile {
    std::string path;
    std::string label;    // file name for display
    uint64_t    bytes = 0;
    std::string arch;
    std::string projector;
    bool        is_projector = false;
};

using ProgressFn = std::function<void(uint64_t got, uint64_t total)>;

class ModelManager {
public:
    ModelManager();

    static const std::vector<Quant> & quants();
    static const char * repo_url();
    static const char * projector_file();

    // Re-reads the models folder and the files the user added by hand.
    void scan();

    const std::vector<LocalFile> & text_models() const { return text_models_; }
    const std::vector<LocalFile> & projectors()   const { return projectors_; }

    std::string path_for_quant(const std::string & quant_id) const;
    bool        have_quant(const std::string & quant_id) const;
    std::string projector_path() const;               // empty when none is usable

    // Registers a file the user picked. Rejects a file that is not this model
    // (or, for a projector, not this model's projector) with a readable reason.
    bool add_file(const std::string & path, std::string & err);

    // Downloads one file into the models folder. Resumes a partial download.
    // Returns false with err set on failure; a cancelled download is not an
    // error and leaves the .part file in place for the next attempt.
    bool download(const std::string & hf_file, uint64_t expect_bytes, ProgressFn progress,
                  const std::atomic<bool> & cancel, std::string & err);

    // Content-Length of a file in the repository, or 0 when offline.
    static uint64_t remote_size(const std::string & hf_file);

private:
    void scan_dir(const std::string & dir);
    std::vector<LocalFile> text_models_;
    std::vector<LocalFile> projectors_;
};

} // namespace r2v
