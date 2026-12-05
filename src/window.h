#pragma once

#include <string>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

namespace r2v {

// Creates the window, starts the UI and runs the message loop.
// demo_image is only used by --demo: the page loads it and starts drawing as
// soon as it is ready, which is how the UI can be checked without a person
// clicking.
int run(HINSTANCE instance, int show_cmd, const std::string & demo_image = {});

} // namespace r2v
