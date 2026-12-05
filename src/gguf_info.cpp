#include "gguf_info.h"
#include "common.h"

#include <cstdio>
#include <cstring>
#include <vector>

namespace r2v {

namespace {

// GGUF value types. Only the ones needed to reach the keys are decoded; the
// rest are skipped by size, because a stray tensor-like array would otherwise
// have to be materialised.
enum : uint32_t {
    T_UINT8 = 0, T_INT8, T_UINT16, T_INT16, T_UINT32, T_INT32, T_FLOAT32, T_BOOL,
    T_STRING, T_ARRAY, T_UINT64, T_INT64, T_FLOAT64,
};

struct Reader {
    const uint8_t * p;
    const uint8_t * end;

    bool need(size_t n) const { return (size_t)(end - p) >= n; }
    template <class T> bool get(T & v) { if (!need(sizeof(T))) return false; memcpy(&v, p, sizeof(T)); p += sizeof(T); return true; }

    bool str(std::string & s) {
        uint64_t n = 0;
        if (!get(n) || !need((size_t)n)) return false;
        s.assign((const char *)p, (size_t)n);
        p += n;
        return true;
    }

    bool skip_value(uint32_t type);
    bool skip_array();
};

bool Reader::skip_array() {
    uint32_t item = 0;
    uint64_t n = 0;
    if (!get(item) || !get(n)) return false;

    switch (item) {
        case T_UINT8: case T_INT8: case T_BOOL:   return need((size_t)n) && ((p += n), true);
        case T_UINT16: case T_INT16:              return need((size_t)n * 2) && ((p += n * 2), true);
        case T_UINT32: case T_INT32: case T_FLOAT32:
                                                  return need((size_t)n * 4) && ((p += n * 4), true);
        case T_UINT64: case T_INT64: case T_FLOAT64:
                                                  return need((size_t)n * 8) && ((p += n * 8), true);
        case T_STRING:
            for (uint64_t i = 0; i < n; ++i) { std::string s; if (!str(s)) return false; }
            return true;
        case T_ARRAY:
            for (uint64_t i = 0; i < n; ++i) if (!skip_array()) return false;
            return true;
        default: return false;
    }
}

bool Reader::skip_value(uint32_t type) {
    switch (type) {
        case T_UINT8: case T_INT8: case T_BOOL:   return need(1) && ((p += 1), true);
        case T_UINT16: case T_INT16:              return need(2) && ((p += 2), true);
        case T_UINT32: case T_INT32: case T_FLOAT32:
                                                  return need(4) && ((p += 4), true);
        case T_UINT64: case T_INT64: case T_FLOAT64:
                                                  return need(8) && ((p += 8), true);
        case T_STRING: { std::string s; return str(s); }
        case T_ARRAY:  return skip_array();
        default: return false;
    }
}

} // namespace

GgufInfo read_gguf_info(const std::string & path) {
    GgufInfo info;

    FILE * f = fopen(path.c_str(), "rb");
    if (!f) { info.error = "cannot open file"; return info; }

    // The header of these files is a few hundred KB at most; 32 MB is already
    // generous. If the keys have not appeared by then, the file is not a GGUF
    // this app understands.
    const size_t cap = 32u * 1024 * 1024;
    std::vector<uint8_t> buf(cap);
    size_t got = fread(buf.data(), 1, cap, f);
    fclose(f);
    buf.resize(got);

    Reader r{buf.data(), buf.data() + buf.size()};

    char magic[4]{};
    if (!r.need(4)) { info.error = "file too small"; return info; }
    memcpy(magic, r.p, 4); r.p += 4;
    if (memcmp(magic, "GGUF", 4) != 0) { info.error = "not a GGUF file"; return info; }

    uint32_t version = 0;
    uint64_t n_tensors = 0, n_kv = 0;
    if (!r.get(version) || !r.get(n_tensors) || !r.get(n_kv)) { info.error = "truncated header"; return info; }
    if (version < 2) { info.error = "unsupported GGUF version " + std::to_string(version); return info; }
    info.n_tensors = n_tensors;

    bool saw_arch = false;
    for (uint64_t i = 0; i < n_kv; ++i) {
        std::string key;
        uint32_t type = 0;
        if (!r.str(key) || !r.get(type)) { info.error = "truncated metadata"; return info; }

        if (type == T_STRING &&
            (key == "general.architecture" || key == "general.name" || key == "clip.projector_type")) {
            std::string v;
            if (!r.str(v)) { info.error = "truncated metadata"; return info; }
            if (key == "general.architecture") { info.arch = v; saw_arch = true; }
            if (key == "general.name")         info.name = v;
            if (key == "clip.projector_type")  info.projector = v;
            if (saw_arch && !info.projector.empty()) break;
            if (saw_arch && i > 40) break; // arch resolved and no projector expected
            continue;
        }
        if (!r.skip_value(type)) { info.error = "malformed metadata"; return info; }
    }

    if (info.arch.empty()) { info.error = "no architecture key"; return info; }
    info.ok = true;
    return info;
}

} // namespace r2v
