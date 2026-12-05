// Records where the process died, in the same log as everything else.
// A crash inside a Windows callback leaves no other trace, and without the
// addresses the only way to find it is to guess.
#pragma once

namespace r2v {

void install_crash_handler();

} // namespace r2v
