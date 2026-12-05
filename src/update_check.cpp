#include "update_check.h"
#include "common.h"

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <winhttp.h>

#include <algorithm>
#include <cstdlib>
#include <vector>

#pragma comment(lib, "winhttp.lib")

namespace r2v {
namespace {

const wchar_t * kHost = L"github.com";
const wchar_t * kLatestPath = L"/finnuen/Raster2Vector/releases/latest";

std::vector<int> version_parts(std::string s) {
    // Tags are plain now, but older ones can carry a leading v.
    if (!s.empty() && (s[0] == 'v' || s[0] == 'V')) s.erase(0, 1);
    std::vector<int> out;
    size_t i = 0;
    for (;;) {
        const size_t dot = s.find('.', i);
        out.push_back(atoi(s.substr(i, dot == std::string::npos ? std::string::npos : dot - i).c_str()));
        if (dot == std::string::npos) break;
        i = dot + 1;
    }
    return out;
}

} // namespace

int compare_versions(const std::string & a, const std::string & b) {
    const std::vector<int> av = version_parts(a);
    const std::vector<int> bv = version_parts(b);
    const size_t n = std::max(av.size(), bv.size());
    for (size_t i = 0; i < n; ++i) {
        const int x = i < av.size() ? av[i] : 0;
        const int y = i < bv.size() ? bv[i] : 0;
        if (x != y) return x < y ? -1 : 1;
    }
    return 0;
}

bool check_for_update(std::string & latest_tag, std::string & release_url) {
    latest_tag.clear();
    release_url.clear();

    HINTERNET ses = WinHttpOpen(L"Raster2Vector", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY,
                                WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!ses) return false;

    HINTERNET con = WinHttpConnect(ses, kHost, INTERNET_DEFAULT_HTTPS_PORT, 0);
    HINTERNET req = nullptr;
    if (con) {
        req = WinHttpOpenRequest(con, L"GET", kLatestPath, nullptr, WINHTTP_NO_REFERER,
                                 WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE);
    }

    bool ok = false;
    if (req) {
        // Redirects off: the Location header is the answer, and not following it
        // keeps this to one request with no rate limit.
        DWORD disable = WINHTTP_DISABLE_REDIRECTS;
        WinHttpSetOption(req, WINHTTP_OPTION_DISABLE_FEATURE, &disable, sizeof(disable));

        // A few seconds is all this gets; a slow or blocked network must not
        // hold anything up.
        int timeout = 4000;
        WinHttpSetOption(req, WINHTTP_OPTION_RECEIVE_TIMEOUT, &timeout, sizeof(timeout));

        if (WinHttpSendRequest(req, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0)
            && WinHttpReceiveResponse(req, nullptr)) {
            wchar_t location[1024]{};
            DWORD len = sizeof(location);
            if (WinHttpQueryHeaders(req, WINHTTP_QUERY_LOCATION, WINHTTP_HEADER_NAME_BY_INDEX,
                                    location, &len, WINHTTP_NO_HEADER_INDEX)) {
                const std::string loc = narrow(location);
                const size_t tag = loc.rfind("/tag/");
                if (tag != std::string::npos) {
                    latest_tag = loc.substr(tag + 5);
                    release_url = loc;
                    ok = !latest_tag.empty();
                }
            }
        }
    }

    if (req) WinHttpCloseHandle(req);
    if (con) WinHttpCloseHandle(con);
    WinHttpCloseHandle(ses);

    if (!ok) logf("update: no release tag in the answer");
    return ok;
}

} // namespace r2v
