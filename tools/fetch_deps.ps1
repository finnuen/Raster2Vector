param(
    [switch]$Force
)

# Fetches everything the build needs that is not checked in:
#   - llama.cpp at the commit the model requires, with the projector patch
#   - the WebView2 SDK (headers + loader DLL)
#   - stb_image
#
# The pinned commit is not optional: unpatched llama.cpp refuses this model's
# projector, and a newer commit may not match the patch.

$ErrorActionPreference = 'Stop'
$root = Split-Path $PSScriptRoot -Parent
Set-Location $root

$commit  = 'ce94c097bc2e6d8023728ce9f85de8247264d8b7'
$patch   = 'third_party/patches/llama.cpp-unlimited-svg.patch'
$webview = '1.0.3351.48'

function Fail($m) { Write-Host "fetch: $m" -ForegroundColor Red; exit 1 }

if (-not (Get-Command git -ErrorAction SilentlyContinue)) { Fail 'git is required.' }

# --- llama.cpp --------------------------------------------------------------

if ($Force -or -not (Test-Path 'third_party/llama.cpp/tools/mtmd/mtmd.cpp')) {
    if (Test-Path 'third_party/llama.cpp/.git') {
        Write-Host 'llama.cpp: reusing the existing checkout'
    } else {
        Write-Host "llama.cpp: fetching $commit"
        New-Item -ItemType Directory -Force -Path 'third_party/llama.cpp' | Out-Null
        Push-Location 'third_party/llama.cpp'
        & git init -q
        & git remote add origin https://github.com/ggml-org/llama.cpp 2>$null
        & git fetch --depth 1 origin $commit
        if ($LASTEXITCODE -ne 0) { Pop-Location; Fail 'cannot fetch llama.cpp' }
        & git checkout -q FETCH_HEAD
        Pop-Location
    }

    $patched = Select-String -Path 'third_party/llama.cpp/tools/mtmd/mtmd.cpp' -Pattern 'unlimitedsvg' -Quiet
    if (-not $patched) {
        Write-Host 'llama.cpp: applying the Unlimited-SVG projector patch'
        Push-Location 'third_party/llama.cpp'
        & git apply "$root\$patch"
        if ($LASTEXITCODE -ne 0) { Pop-Location; Fail 'the patch did not apply' }
        Pop-Location
    }
}

if (-not (Test-Path $patch)) { Fail "missing $patch" }

# --- WebView2 SDK -----------------------------------------------------------

if ($Force -or -not (Test-Path 'third_party/webview2/runtimes/win-x64/native/WebView2Loader.dll')) {
    Write-Host "WebView2 SDK: $webview"
    $tmp = Join-Path $env:TEMP "webview2-$webview.zip"
    Invoke-WebRequest -Uri "https://www.nuget.org/api/v2/package/Microsoft.Web.WebView2/$webview" -OutFile $tmp
    Expand-Archive -Path $tmp -DestinationPath 'third_party/webview2' -Force
    Add-Type -AssemblyName Microsoft.VisualBasic
    [Microsoft.VisualBasic.FileIO.FileSystem]::DeleteFile($tmp, 'OnlyErrorDialogs', 'SendToRecycleBin')
}

Write-Host 'dependencies ready' -ForegroundColor Green
