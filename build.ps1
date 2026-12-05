param(
    [switch]$KeepVersion,
    [string]$Version,
    [ValidateSet('cpu', 'cuda', 'vulkan')][string]$Backend = 'cpu',
    [string]$CudaRoot = 'E:\CUDA',
    [string]$VulkanRoot = 'E:\VulkanSDK',
    [switch]$Clean
)

# Builds Raster2Vector from a clean clone in one command.
#
# Versioning follows the project rule: the build owns the number. A missing
# version.txt means this is the first build, which stays at 1.0; every later
# build bumps the last digit unless -KeepVersion or -Version is passed.

$ErrorActionPreference = 'Stop'
$root = $PSScriptRoot
Set-Location $root

function Fail($msg) { Write-Host "build: $msg" -ForegroundColor Red; exit 1 }

# --- prerequisites, named ---------------------------------------------------

foreach ($tool in 'cmake', 'ninja', 'gcc', 'g++') {
    if (-not (Get-Command $tool -ErrorAction SilentlyContinue)) {
        Fail "missing '$tool'. Install CMake, Ninja and a MinGW-w64 GCC, then run this again."
    }
}

if (-not (Test-Path 'third_party/llama.cpp/tools/mtmd/mtmd.cpp')) {
    Fail "llama.cpp is not vendored. Run tools/fetch_deps.ps1 first."
}
if (-not (Test-Path 'third_party/webview2/runtimes/win-x64/native/WebView2Loader.dll')) {
    Fail "the WebView2 SDK is not vendored. Run tools/fetch_deps.ps1 first."
}
if (-not (Test-Path 'res/app.ico')) {
    Fail "res/app.ico is missing. Run tools/make_icon.ps1."
}

# --- version ----------------------------------------------------------------

function Bump([string]$v) {
    $p = $v.Split('.')
    if ($p.Count -ge 3) { return "$($p[0]).$($p[1]).$([int]$p[2] + 1)" }
    if ($p.Count -eq 2) { return "$($p[0]).$([int]$p[1] + 1)" }
    return "1.0"
}

$vfile = Join-Path $root 'version.txt'
if ($Version) {
    $appVersion = $Version
} elseif (Test-Path $vfile) {
    $current = (Get-Content $vfile -Raw).Trim()
    $appVersion = if ($KeepVersion) { $current } else { Bump $current }
} else {
    $appVersion = '1.0'
}
Set-Content -Path $vfile -Value $appVersion -NoNewline

Write-Host "Raster2Vector v$appVersion  (backend: $Backend)"

# --- configure and build ----------------------------------------------------

if ($Clean -and (Test-Path 'out')) {
    Add-Type -AssemblyName Microsoft.VisualBasic
    [Microsoft.VisualBasic.FileIO.FileSystem]::DeleteDirectory(
        (Join-Path $root 'out'), 'OnlyErrorDialogs', 'SendToRecycleBin')
}

$configure = @(
    '-B', 'out', '-G', 'Ninja',
    '-DCMAKE_BUILD_TYPE=Release',
    '-DCMAKE_C_COMPILER=gcc',
    '-DCMAKE_CXX_COMPILER=g++',
    "-DAPP_VERSION:STRING=$appVersion",
    "-DBACKEND=$Backend"
)
if ($Backend -eq 'cuda') {
    if (-not (Test-Path (Join-Path $CudaRoot 'bin\nvcc.exe'))) {
        Fail "no CUDA toolkit at $CudaRoot. Run tools\fetch_cuda.ps1 first, or pass -CudaRoot."
    }
    $configure += "-DCUDAToolkit_ROOT=$CudaRoot"
    Write-Host "CUDA toolkit: $CudaRoot"
}
if ($Backend -eq 'vulkan') {
    if (-not $VulkanRoot) { $VulkanRoot = 'E:\VulkanSDK' }
    # The SDK installs into <root>\<version>; find the deepest folder holding
    # glslc so either layout works.
    $glslc = Get-ChildItem $VulkanRoot -Recurse -Filter 'glslc.exe' -ErrorAction SilentlyContinue | Select-Object -First 1
    if (-not $glslc) {
        Fail "no Vulkan SDK under $VulkanRoot (glslc.exe not found). Install it there or pass -VulkanRoot."
    }
    $env:VULKAN_SDK = Split-Path (Split-Path $glslc.FullName -Parent) -Parent
    $env:PATH = (Join-Path $env:VULKAN_SDK 'Bin') + ';' + $env:PATH
    Write-Host "Vulkan SDK: $env:VULKAN_SDK"
}
& cmake @configure
if ($LASTEXITCODE -ne 0) { Fail 'cmake configure failed' }

$jobs = if ($env:NUMBER_OF_PROCESSORS) { $env:NUMBER_OF_PROCESSORS } else { 4 }
& cmake --build out -j $jobs
if ($LASTEXITCODE -ne 0) { Fail 'build failed' }

$exe = Join-Path $root "build\Raster2Vector_v$appVersion.exe"
if (-not (Test-Path $exe)) { Fail "the build finished but $exe was not produced" }

$size = [math]::Round((Get-Item $exe).Length / 1MB, 1)
Write-Host ""
Write-Host "built: $exe ($size MB)" -ForegroundColor Green
Write-Host $exe
