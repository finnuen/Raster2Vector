#include "settings.h"
#include "common.h"

#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include <cstdio>
#include <cstdlib>
#include <sstream>

namespace r2v {

static std::string settings_path() { return app_dir() + "\\settings.ini"; }

void Settings::load() {
    std::string text;
    if (!read_file(settings_path(), text)) return;

    std::istringstream in(text);
    std::string line;
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.empty() || line[0] == '#') continue;
        size_t eq = line.find('=');
        if (eq == std::string::npos) continue;

        std::string k = line.substr(0, eq);
        std::string v = line.substr(eq + 1);

        if      (k == "quant")  quant = v;
        else if (k == "model")  model = v;
        else if (k == "mmproj") mmproj = v;
        else if (k == "ctx")    ctx = atoi(v.c_str());
        else if (k == "last_image_dir") last_image_dir = v;
        else if (k == "win_x")  win_x = atoi(v.c_str());
        else if (k == "win_y")  win_y = atoi(v.c_str());
        else if (k == "win_w")  win_w = atoi(v.c_str());
        else if (k == "win_h")  win_h = atoi(v.c_str());
        else if (k == "left_collapsed") left_collapsed = v == "1";
        else if (k == "cpu_mode") cpu_mode = v == "1";
        else if (k == "model")  extra_models.push_back(v);
        else if (k == "proj")   extra_mmproj.push_back(v);
    }

    // A window dragged onto a monitor that is no longer connected would open
    // off-screen forever, so fall back to the default placement.
    if (win_w < 900 || win_h < 600) { win_w = 1240; win_h = 800; }
    if (win_x != kNoPos) {
        int sw = GetSystemMetrics(SM_CXVIRTUALSCREEN);
        int sx = GetSystemMetrics(SM_XVIRTUALSCREEN);
        if (win_x + 200 < sx || win_x > sx + sw - 200) { win_x = win_y = kNoPos; }
    }
}

void Settings::save() const {
    ensure_dir(app_dir());
    std::ostringstream out;
    out << "# Raster2Vector settings - delete this file to reset the app\n";
    out << "quant=" << quant << "\n";
    out << "model=" << model << "\n";
    out << "mmproj=" << mmproj << "\n";
    out << "ctx=" << ctx << "\n";
    out << "last_image_dir=" << last_image_dir << "\n";
    for (const auto & m : extra_models) out << "model=" << m << "\n";
    for (const auto & m : extra_mmproj) out << "proj=" << m << "\n";
    out << "win_x=" << win_x << "\n";
    out << "win_y=" << win_y << "\n";
    out << "win_w=" << win_w << "\n";
    out << "win_h=" << win_h << "\n";
    out << "left_collapsed=" << (left_collapsed ? 1 : 0) << "\n";
    out << "cpu_mode=" << (cpu_mode ? 1 : 0) << "\n";

    std::string text = out.str();
    if (!write_file(settings_path(), text)) logf("settings: cannot write %s", settings_path().c_str());
}

} // namespace r2v
