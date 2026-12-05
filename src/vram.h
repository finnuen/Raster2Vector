// Hardware check. The app refuses to run rather than spill the model to the
// CPU, so this decides what can be selected. The number that matters is the
// DXGI *budget* for the local memory segment: what Windows will actually let
// this process allocate, which is smaller than the card's nominal VRAM.
#pragma once

#include <string>
#include <cstdint>

namespace r2v {

struct GpuInfo {
    bool        ok = false;         // a Direct3D 12-class adapter was found
    bool        nvidia = false;
    std::string error;
    std::string name;               // "NVIDIA GeForce RTX 3050"
    uint64_t    dedicated = 0;      // bytes of dedicated VRAM
    uint64_t    budget = 0;         // bytes this process may allocate, local segment
    uint64_t    free_bytes = 0;     // budget - current usage
    // What the app will actually spend. The DXGI budget counts shared system
    // memory on some drivers and can exceed the card's own VRAM; a model sized
    // against that number spills to the host and crawls.
    uint64_t    usable = 0;
};

GpuInfo query_gpu();

// Everything the model needs resident, at the given context length.
// The KV figure follows the shipped model's own metadata: 12 blocks,
// 10 kv heads, head_dim 128, f16 KV.
uint64_t kv_bytes_for_context(int n_ctx);
uint64_t need_bytes(uint64_t model_bytes, uint64_t mmproj_bytes, int n_ctx);

// The vision encoder's peak compute buffer for the single 2048x2048 view.
// Measured against the real files: ggml asks for a 4,907,872,512 byte Vulkan
// buffer while encoding, and fails below that at any context length. It is not
// a function of the quant — the projector is the same file for every one.
constexpr uint64_t kVisionPeakBytes = 4907872512ull;

// Extra headroom left for the desktop compositor; a model that fits only by
// using the last megabytes is a model that will fail to allocate.
constexpr uint64_t kGpuReserve = 320ull * 1024 * 1024;

} // namespace r2v
