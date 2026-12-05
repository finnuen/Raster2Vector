# Raster2Vector — working notes

Raster2Vector turns a picture into an SVG drawing with **Unlimited-SVG**
(`Xylolabs/Unlimited-SVG-GGUF`), running the model locally. The window is a
Win32 shell around a WebView2 panel: the left side holds the input image, the
right side renders the SVG as the model writes it, stroke by stroke. Nothing
leaves the machine — the only network use is downloading model files from
Hugging Face.

## Build and run

```powershell
tools\fetch_deps.ps1        # llama.cpp at the pinned commit + patch, WebView2 SDK
tools\make_icon.ps1         # res/app.ico (only needed if it is missing)
build.ps1 -Backend vulkan   # the release build; finds the SDK at E:\VulkanSDK
build.ps1                   # CPU build, for tests that must not need a GPU
```

The Vulkan SDK lives at `E:\VulkanSDK` (installed by hand with the LunarG
installer; only the Core component is needed). `build.ps1` locates `glslc.exe`
under it, sets `VULKAN_SDK` for CMake and compiles the shaders with it. Pass
`-VulkanRoot` if it is somewhere else.

The CUDA backend is still there for a machine with MSVC and the CUDA Toolkit:
`tools\fetch_cuda.ps1` puts a toolkit on `E:\CUDA` without an installer, but
`nvcc` refuses MinGW as its host compiler, so a CUDA build means a full MSVC
toolchain and a rebuild with it.

Requirements: MinGW-w64 GCC (winlibs), CMake, Ninja. The backend is chosen at
build time:

| `-Backend` | Build needs | Ships | Runs on |
| --- | --- | --- | --- |
| `vulkan` | the Vulkan SDK (`E:\VulkanSDK`) | one exe | NVIDIA, AMD, Intel |
| `cpu` | nothing extra | one exe | anything, far too slowly to be useful (test path only) |
| `cuda` | MSVC + the CUDA Toolkit | exe + `cublas64_13.dll` + `cublasLt64_13.dll` (~400 MB) | NVIDIA |

`vulkan-1.dll` comes from the graphics driver, so the Vulkan build is still one
file to hand over. Windows has no static cuBLAS — verified against the CUDA 13.5
redistributable, which contains only import libraries for those two DLLs — so
`cuda` is the one backend that cannot be a single file. `nvcc` also refuses
MinGW (`Cannot find compiler 'cl.exe'`), so a CUDA build means MSVC for
everything.

`build.ps1` owns the version: it reads `version.txt`, bumps the last digit, and
writes the number into the file version, the product version and the window
title. `-KeepVersion` rebuilds the current number, `-Version 1.2` sets it.
A missing `version.txt` means first build and stays at `1.0`.

## Checking it still works

```powershell
build\Raster2Vector_v1.0.exe --selftest
```

Runs without a window and prints PASS/FAIL for: JSON bridge parsing, image
decode + 2048x2048 pad, GGUF header reading, the GPU query, KV sizing and the
settings round-trip. Exit code 0 means everything passed.

```powershell
build\Raster2Vector_v1.0.exe --convert image.png --out drawing.svg --tokens 200
```

The whole pipeline headless: loads the model named in settings (or `--model` /
`--mmproj`), writes the SVG to stdout, timings to stderr. `--tokens` caps the run
so a check does not take ten minutes.

```powershell
build\Raster2Vector_v1.0.exe --download Unlimited-SVG-IQ4_XS.gguf
```

Downloads one file from the repository into the models folder, with the same
code the UI uses (resume, progress, the finished-file rename). Check it after
touching `model_manager.cpp`.

```powershell
tools\shot.ps1 -AppArgs "--demo <image>"
```

Opens the window, loads that image and starts drawing, then saves a screenshot
of the screen. `--demo` is how the UI is checked without a person clicking.

```powershell
# with WEBVIEW2_ADDITIONAL_BROWSER_ARGUMENTS=--remote-debugging-port=9223
node tools\ui-drive.mjs 9223 "document.getElementById('btn-model').click()"
```

Drives the running page over the DevTools protocol, for checking the model
sheet, the dimmed quants and the download flow. `tools\windowshot.ps1` captures
just the app window, so it does not steal focus from the user.

Log: `%LOCALAPPDATA%\Raster2Vector\raster2vector.log`.

## Where things live

| Path | What |
| --- | --- |
| `src/main.cpp` | entry point, command line, single instance, COM + DPI order |
| `src/window.cpp` | all app state, the command/event bridge, worker threading, dialogs |
| `src/webview.cpp` | WebView2 host, loader extraction, embedded UI extraction |
| `src/engine.cpp` | the only file that touches llama.cpp / mtmd |
| `src/image_prep.cpp` | WIC decode, EXIF rotation, white flatten, 2048 letterbox, bicubic |
| `src/model_manager.cpp` | known quants, disk scan, validation, HF download |
| `src/vram.cpp` | DXGI budget, KV sizing, fit arithmetic |
| `src/settings.cpp` | the only reader/writer of `settings.ini` |
| `src/gguf_info.cpp` | minimal GGUF header reader used to validate files |
| `src/selftest.cpp` | headless checks, `--convert` and `--download` |
| `src/crash_handler.cpp` | writes the faulting address and a stack to the log |
| `tools/` | fetch deps, make icon, screenshot and page-driving helpers |
| `ui/` | the page: `index.html`, `app.css`, `app.js` (no framework, no build step) |
| `res/` | icon, manifest, resource script template |
| `third_party/` | llama.cpp (pinned + patched) and the WebView2 SDK — see "do not edit" |

## What must keep working

- **The projector patch.** The model's vision projector is type `unlimitedsvg`;
  unpatched llama.cpp refuses it. `third_party/patches/llama.cpp-unlimited-svg.patch`
  is applied to llama.cpp commit `ce94c09`. Do not move that commit.
- **Flash attention stays off.** The image chunk is evaluated with a non-causal
  mask; the model card's reference command uses `--flash-attn off`, and
  `engine.cpp` matches it.
- **Prompt order and text.** The image comes first, then the literal `" SVG:"`
  (leading space, no newline). The model's chat template is a plain
  concatenation, so there is nothing else to apply.
- **Image prep.** 2048x2048, aspect preserved, letterboxed on gray 127,
  transparency flattened onto white. A different prep changes the output.
- **GPU fit is checked before loading, and CPU mode is the fallback.** A quant
  that does not fit is dimmed and unselectable. If nothing fits — which is the
  case on any 6-8 GB card, because the encoder alone wants 4.9 GB — `run()`
  switches to CPU mode automatically rather than leaving the app unusable. The
  encoder's peak is in the math, never a guess.
- **Two bar classes, deliberately.** The header is `.topbar`, the progress bar
  is `.bar`. They were once both `.bar`, and the progress bar's `height: 4px`
  silently squashed the header until the chips were clipped behind the title
  bar. Do not merge them.
- **The WebView is hosted in a child window** (`view_host` in `window.cpp`),
  sized to the client area, not parented to the main window. That host is what a
  dropped file lands on, so it needs `DragAcceptFiles` and the `WM_DROPFILES`
  subclass in `host_wnd_proc`; the main window's handler alone is not enough and
  drag-and-drop silently does nothing.
- **`AllowExternalDrop` is FALSE** on the WebView2 controller, which is what
  leaves the Chromium windows out of the drop chain (`acceptfiles=no`). Turning
  it back on takes drops away from the host window.
- **One file, and the import table proves it.** The exe links `-static`,
  `-static-libgcc` and `-static-libstdc++`, the static `libgomp.a` is forced in
  `CMakeLists.txt`, and `src/mingw_compat.c` supplies the `dl*` stubs libgomp's
  offload objects reference. `objdump -p` must show nothing but Windows system
  DLLs and `vulkan-1.dll` (which comes from the graphics driver). If a MinGW
  runtime DLL appears there, the release is no longer one file.
- **The WebView2 loader and the whole UI are embedded as RCDATA** and written to
  `%LOCALAPPDATA%\Raster2Vector` at startup; nothing is read from beside the exe.
- **CPU weight repacking is on** (`EngineConfig::use_extra_bufts`). It roughly
  doubles quantized matmul speed on a CPU. It segfaulted once in the image batch
  with an earlier CPU-only build (`ggml_gemv_iq4_nl_8x8_q8_0`) and has been clean
  since; if that crash comes back, set the flag false rather than guess.

## Compute paths and the numbers behind them

| | Image encode | Drawing | Total for a simple drawing |
| --- | --- | --- | --- |
| CPU (4 physical cores, this machine) | ~86-95 s | ~24 tok/s | ~110 s |
| GPU (needs ~8 GB VRAM) | ~1-2 s | ~40-70 tok/s | ~20-30 s |

The GPU figure is the design target, not a measurement: no machine with enough
VRAM has been available to run it. The CPU figure is measured on an RTX 3050
laptop (6 GB) where the encoder does not fit.

**Why 8 GB for a 1.6 GB model.** Weights are 1.6 GB + 0.85 GB projector, but the
vision encoder's *scratch* is 4.9 GB: it works on the 2048x2048 pixel grid
(146x146 patches) with the full attention matrix, because the model card requires
flash attention off. That is `kVisionPeakBytes` in `vram.h`, measured, and it is
included in every fit decision. A 6 GB card has a GPU and still cannot run this.

`run()` turns CPU mode on automatically when no quant fits, so a machine below
the GPU floor still draws instead of showing a wall of dimmed rows.

## Do not edit

- `third_party/llama.cpp/**` — vendored at a pinned commit with a patch applied.
  Changes are lost on the next `fetch_deps.ps1 -Force`.
- `third_party/webview2/**` — a downloaded SDK.
- `out/**`, `build/**` — build output.
- `src/version.h.in`, `src/version.rc.in` — templates; the values are written by
  CMake from the version `build.ps1` passes in.
- `%LOCALAPPDATA%\Raster2Vector\ui\**` — written from the embedded copies at
  every launch. Edit `ui/` at the repo root instead.

## Recipes

**Add a setting.** `src/settings.h` (field), `src/settings.cpp` (a `k == "..."` line
in `load` and a line in `save`), then a control in `ui/index.html` and handling in
`ui/app.js` that sends a command — add the command in `App::handle` in
`src/window.cpp`.

**Add a UI command.** Three places: the `if (cmd == "...")` branch in
`App::handle`, a function on `App` that does the work, and the JS that sends it.
Answers go back with `post_event("{\"ev\":...}")` and are handled in `onEvent`
in `ui/app.js`.

**Change what the app generates.** `svg_prompt()` in `src/engine.cpp`, and the
sampler settings in the same file (currently greedy, `n_predict` from the config).

**Add or change a quant.** `ModelManager::quants()` in `src/model_manager.cpp`
(id, file name, size, note). Sizes come from the model card; the fit arithmetic
and the sheet follow automatically.

**Tune the VRAM estimate.** `kComputeOverhead`, `kGpuReserve` in `src/vram.cpp`;
`kv_bytes_for_context` follows the model metadata (12 blocks, 10 kv heads,
head_dim 128, f16 KV).

## Architecture in one paragraph

`window.cpp` owns everything; it starts a worker thread for any long job and
collects the results in a mutex-guarded queue that a window message drains, so
the UI is never blocked and generation survives minimising. The engine is a
narrow seam: `load()` and `convert()` and nothing else — the UI cannot reach
into llama.cpp, and the engine never calls the UI. The page is served from
`https://raster2vector.local/` (a WebView2 virtual host mapped to the extracted
UI folder) rather than `file://`, so it behaves like a normal secure origin and
can be opened in DevTools.
