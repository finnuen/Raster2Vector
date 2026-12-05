// Settings live in one file, behind one door: %LOCALAPPDATA%\Raster2Vector\settings.ini
// Delete the file to reset the app.
#pragma once

#include <string>
#include <vector>

namespace r2v {

// Sentinel for "the window has never been placed".
constexpr int kNoPos = 0x7FFFFFFF;

struct Settings {
    std::string quant;                // quant id, empty = none chosen yet
    std::string model;                // absolute path of the chosen text model
    std::string mmproj;               // path to the vision projector, empty = none
    int         ctx = 0;              // 0 = auto (largest that fits)
    std::string last_image_dir;
    std::vector<std::string> extra_models;   // GGUF files the user added by hand
    std::vector<std::string> extra_mmproj;   // projector files the user added by hand

    int  win_x = kNoPos, win_y = kNoPos, win_w = 1240, win_h = 800;
    bool left_collapsed = false;
    // The model's vision encoder needs ~4.9 GB of its own, so a 6-8 GB card
    // cannot run it on the GPU at all. CPU mode is the way such a machine still
    // gets a drawing; it is opt-in because it is roughly ten times slower.
    bool cpu_mode = false;

    void load();
    void save() const;
};

} // namespace r2v
