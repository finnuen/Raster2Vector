// Headless checks. The window is not involved, so an agent can tell whether
// the parts that carry logic still work without seeing the screen.
//
//   Raster2Vector.exe --selftest            quick checks, passes or fails
//   Raster2Vector.exe --convert in.png      full run, SVG written to stdout
#pragma once

#include <string>

namespace r2v {

int selftest();
int convert_cli(const std::string & image_path, const std::string & model, const std::string & mmproj,
                int ctx, int n_predict, bool force_cpu, const std::string & out_path);
int download_cli(const std::string & hf_file);

} // namespace r2v
