// Asks GitHub for the newest release tag. Deliberately tiny: one request, no
// JSON parser, no certificate bundle. The redirect on /releases/latest carries
// the tag in its Location header, and asking for it is cheaper than fetching
// and parsing a JSON body.
#pragma once

#include <string>

namespace r2v {

// Blocking; call it from a worker thread. On success fills in the newest tag
// (e.g. "1.3") and the page that will tell the user what changed.
bool check_for_update(std::string & latest_tag, std::string & release_url);

// -1, 0 or 1. Compares the numbers, not the strings, and treats a missing part
// as zero so that 1.10 sorts above 1.9.
int compare_versions(const std::string & a, const std::string & b);

} // namespace r2v
