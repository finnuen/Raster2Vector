// Turns whatever the user dropped into exactly what the model's projector was
// built for: a 2048x2048 RGB view, aspect preserved, letterboxed on gray, with
// transparency flattened onto white. This mirrors the prep script the model
// card ships, because a different prep changes what the model sees.
#pragma once

#include <string>
#include <vector>
#include <cstdint>

namespace r2v {

struct PreparedImage {
    int width = 0;
    int height = 0;
    std::vector<uint8_t> rgb;   // width*height*3
};

bool prepare_image(const std::string & path, PreparedImage & out, std::string & err);

constexpr int kModelImageSize = 2048;

} // namespace r2v
