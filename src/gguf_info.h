// Reads just the GGUF header keys the app needs to tell a text model from a
// projector, and to refuse a model that is not the one this app was built for.
// Full GGUF parsing is llama.cpp's job; this only walks the key/value block.
#pragma once

#include <string>
#include <cstdint>

namespace r2v {

struct GgufInfo {
    bool        ok = false;
    std::string error;
    std::string arch;            // general.architecture, e.g. "deepseek2-ocr" or "clip"
    std::string name;            // general.name
    std::string projector;       // clip.projector_type, e.g. "unlimitedsvg"
    uint64_t    n_tensors = 0;
};

GgufInfo read_gguf_info(const std::string & path);

} // namespace r2v
