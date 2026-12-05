Direct download latest

Windows 10/11  :  https://github.com/finnuen/Raster2Vector/releases/latest/download/Raster2Vector.exe

# Raster2Vector

Drop in a picture, press **Start drawing**, and watch a drawing appear on the
right side of the window as it is written — one path, one stroke at a time — in
plain SVG you can save and edit anywhere.

![Raster2Vector](docs/app.png)

The drawing is made by **Unlimited-SVG** (`Xylolabs/Unlimited-SVG-GGUF`), a
vision model running entirely on your own machine through llama.cpp. Nothing is
uploaded; the only network use is downloading the model files the first time.

## What it does

- **Side by side** — the image you gave it on the left, the drawing being made on
  the right, updating live as tokens arrive.
- **Works while minimised** — generation runs off the UI thread, so the window
  can go to the taskbar and the work continues; the title bar carries a running
  character count.
- **Chooses the compute path itself** — the GPU when it can hold the model, the
  CPU when it cannot, and it says which one is in use in the top bar.
- **Only one model** — a file is accepted only if its architecture is
  `deepseek2-ocr`, and a projector only if it is this model's `unlimitedsvg`
  projector. A wrong GGUF is refused with a reason instead of failing later.

## What it needs

| | |
| --- | --- |
| OS | Windows 10 or 11, 64-bit |
| WebView2 Runtime | built into Windows 11; present on up-to-date Windows 10. If it is missing the app says so by name |
| Graphics driver | any NVIDIA, AMD or Intel driver from 2016 on, which is where `vulkan-1.dll` comes from |
| Disk | ~2.5 GB for the model files, plus a few MB in `%LOCALAPPDATA%` |
| Internet | for the first run only, to download the model |

It is one file. No installer, no admin rights, no DLL beside it: everything it
needs is either inside the exe or part of Windows and the graphics driver.

## GPU or CPU

The model is 1.6 GB, but its image encoder needs **4.9 GB of working memory** for
the single 2048x2048 view — the attention matrix over a 146x146 patch grid, with
flash attention off as the model card requires. Add the text model and the
projector and a run wants about **8 GB of VRAM**.

| Your GPU | What happens |
| --- | --- |
| ~8 GB or more | draws on the GPU, about 20–30 s per drawing |
| less than that | the app switches to CPU mode by itself, about 2 minutes per drawing |

![Model sheet on a GPU that cannot hold the encoder](docs/gpu-too-small.png)

The sheet shows every quant with the memory it would need and dims the ones that
cannot fit. On a 6 GB card the encoder does not fit at any quant or context
length, which is why the app offers CPU mode rather than pretending.

![CPU mode](docs/cpu-mode.png)

CPU mode is roughly ten times slower, and honest about it.

Virtual machines, Windows Sandbox and most remote sessions have no Vulkan driver,
so they cannot use the GPU path at all — and a machine with no `vulkan-1.dll`
will refuse to start the exe. If you are testing in a sandbox, that is the one
failure you will meet, and it is a missing driver rather than a missing file.

## Model files

The app downloads them from Hugging Face on demand, into
`%LOCALAPPDATA%\Raster2Vector\models`:

| File | Size |
| --- | --- |
| `mmproj-Unlimited-SVG-BF16.gguf` (vision projector, always required) | 868 MB |
| `Unlimited-SVG-IQ4_XS.gguf` | 1.64 GB |
| `Unlimited-SVG-Q4_K_M.gguf` | 1.95 GB |
| `Unlimited-SVG-Q5_K_M.gguf` | 2.22 GB |
| `Unlimited-SVG-Q6_K.gguf` | 2.61 GB |
| `Unlimited-SVG-Q8_0.gguf` | 3.13 GB |
| `Unlimited-SVG-BF16.gguf` | 5.88 GB |

Already have a file? *Add model file…* registers it in place; the app reads only
its header to check what it is.

## Speed, measured

| | Image encode | Drawing | A simple drawing end to end |
| --- | --- | --- | --- |
| GPU (8 GB+) | ~1–2 s | ~40–70 tok/s | ~20–30 s |
| CPU (4 cores) | ~80–95 s | ~25 tok/s | ~110 s |

The encode is a fixed cost per image, paid once however long the drawing runs.
The GPU figures are the design target; the CPU row is measured on an RTX 3050
laptop where the encoder does not fit.

## Building

```powershell
tools\fetch_deps.ps1        # llama.cpp at the pinned commit + patch, WebView2 SDK
tools\make_icon.ps1         # res/app.ico, only if it is missing
build.ps1 -Backend vulkan   # the release build; finds the SDK at E:\VulkanSDK
build.ps1                   # CPU build, for tests that do not need a GPU
```

Requirements: MinGW-w64 GCC (winlibs), CMake, Ninja, and the Vulkan SDK for the
release build. The executable lands in `build\Raster2Vector_v<version>.exe`.

The CUDA backend exists (`-Backend cuda`) but is not the shipped one: `nvcc`
refuses MinGW, so it needs MSVC, and Windows has no static cuBLAS, so it would
ship two ~400 MB DLLs beside the exe. See `AGENTS.md` for the layout, the
constraints that must not be broken, and how to check a change.

## Credits

- Model: [Xylolabs/Unlimited-SVG-GGUF](https://huggingface.co/Xylolabs/Unlimited-SVG-GGUF),
  built on Baidu's [Unlimited-SVG](https://huggingface.co/baidu/Unlimited-SVG). MIT licence.
- Inference: [llama.cpp](https://github.com/ggml-org/llama.cpp) at commit
  `ce94c09`, with the projector patch published with the model.
- The vision projector is a custom type (`unlimitedsvg`), which is why the pinned
  llama.cpp is patched rather than taken from a package.
