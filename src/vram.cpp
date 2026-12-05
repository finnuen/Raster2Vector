#include "vram.h"
#include "common.h"

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <dxgi1_4.h>
#include <d3d11.h>

#include <algorithm>

namespace r2v {

namespace {
// CUDA context and graph buffers for the text model.
constexpr uint64_t kComputeOverhead = 700ull * 1024 * 1024;
constexpr uint64_t kBytesPerToken  = 61440;                 // see kv_bytes_for_context
}

uint64_t kv_bytes_for_context(int n_ctx) {
    if (n_ctx <= 0) return 0;
    return (uint64_t)n_ctx * kBytesPerToken;
}

uint64_t need_bytes(uint64_t model_bytes, uint64_t mmproj_bytes, int n_ctx) {
    // The encoder's peak is not optional and not shared with the text model:
    // it is allocated while the text model already holds its own buffers.
    return model_bytes + mmproj_bytes + kv_bytes_for_context(n_ctx) + kComputeOverhead + kVisionPeakBytes;
}

GpuInfo query_gpu() {
    GpuInfo info;

    // Kept alive for the lifetime of the process: the budget is only meaningful
    // while a device exists on the adapter.
    static ID3D11Device * s_device = nullptr;

    IDXGIFactory1 * factory = nullptr;
    if (FAILED(CreateDXGIFactory1(__uuidof(IDXGIFactory1), (void **)&factory))) {
        info.error = "cannot create DXGI factory";
        return info;
    }

    struct Candidate { IDXGIAdapter1 * adapter; DXGI_ADAPTER_DESC1 desc; bool nvidia; };
    std::vector<Candidate> candidates;
    IDXGIAdapter1 * adapter = nullptr;
    for (UINT i = 0; factory->EnumAdapters1(i, &adapter) != DXGI_ERROR_NOT_FOUND; ++i) {
        DXGI_ADAPTER_DESC1 desc{};
        if (SUCCEEDED(adapter->GetDesc1(&desc)) && !(desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE)) {
            candidates.push_back({adapter, desc, desc.VendorId == 0x10DE});
        } else {
            adapter->Release();
        }
        adapter = nullptr;
    }

    if (candidates.empty()) {
        factory->Release();
        info.error = "no Direct3D adapter found";
        return info;
    }

    // The app only runs on NVIDIA (CUDA build), so prefer an NVIDIA adapter;
    // among those, the one with the most memory.
    const Candidate * best = nullptr;
    for (const auto & c : candidates) {
        if (!c.nvidia) continue;
        if (!best || c.desc.DedicatedVideoMemory > best->desc.DedicatedVideoMemory) best = &c;
    }
    if (!best) {
        for (const auto & c : candidates) {
            if (!best || c.desc.DedicatedVideoMemory > best->desc.DedicatedVideoMemory) best = &c;
        }
    }

    info.ok        = true;
    info.nvidia    = best->nvidia;
    info.name      = narrow(best->desc.Description);
    info.dedicated = best->desc.DedicatedVideoMemory;

    if (!s_device) {
        D3D_FEATURE_LEVEL fl{};
        D3D11CreateDevice(best->adapter, D3D_DRIVER_TYPE_UNKNOWN, nullptr, 0, nullptr, 0,
                          D3D11_SDK_VERSION, &s_device, &fl, nullptr);
    }

    IDXGIAdapter3 * a3 = nullptr;
    if (best->adapter->QueryInterface(__uuidof(IDXGIAdapter3), (void **)&a3) == S_OK) {
        DXGI_QUERY_VIDEO_MEMORY_INFO mi{};
        if (SUCCEEDED(a3->QueryVideoMemoryInfo(0, DXGI_MEMORY_SEGMENT_GROUP_LOCAL, &mi))) {
            info.budget     = mi.Budget;
            info.free_bytes = mi.Budget > mi.CurrentUsage ? mi.Budget - mi.CurrentUsage : 0;
        }
        a3->Release();
    }
    // A driver that will not report a budget still gets the nominal figure,
    // minus a slice for the desktop.
    if (info.budget == 0) {
        info.budget     = info.dedicated * 85 / 100;
        info.free_bytes = info.budget;
    }

    // Cap at the card's own memory: shared-memory spill looks like headroom to
    // DXGI and performs like a CPU.
    info.usable = info.dedicated ? std::min(info.budget, info.dedicated * 90 / 100) : info.budget;

    for (auto & c : candidates) c.adapter->Release();
    factory->Release();
    return info;
}

} // namespace r2v
