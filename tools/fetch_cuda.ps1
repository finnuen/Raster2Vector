param(
    [string]$Root = "E:\CUDA",
    [switch]$Force
)

# Puts a working CUDA toolkit on disk without NVIDIA's installer: no admin, no
# registry entries, no PATH changes. The components are the same archives the
# installer uses, straight from NVIDIA's redistributable index.
#
#   nvcc + headers + cudart + cuBLAS   -- 443 MB download, ~1 GB unpacked
#
# Used by build.ps1 -Backend cuda via -DCUDAToolkit_ROOT=<Root>.

$ErrorActionPreference = 'Stop'
$version = '13.5.0'
$parts = @(
    'cuda_nvcc/windows-x86_64/cuda_nvcc-windows-x86_64-13.5.37-archive.zip',
    'cuda_cudart/windows-x86_64/cuda_cudart-windows-x86_64-13.5.37-archive.zip',
    'libcublas/windows-x86_64/libcublas-windows-x86_64-13.10.0.20-archive.zip'
)

$base = "https://developer.download.nvidia.com/compute/cuda/redist"
$dl = Join-Path $Root '_download'
New-Item -ItemType Directory -Force -Path $Root, $dl | Out-Null

if ((Test-Path (Join-Path $Root 'bin\nvcc.exe')) -and -not $Force) {
    Write-Host "CUDA already present at $Root"
} else {
    foreach ($p in $parts) {
        $name = Split-Path $p -Leaf
        $out = Join-Path $dl $name
        if ((Test-Path $out) -and -not $Force) {
            Write-Host "have $name"
        } else {
            Write-Host "fetching $name"
            curl.exe -sSL --retry 3 -o $out "$base/$p"
        }
        Write-Host "  unpacking $name"
        Expand-Archive -Path $out -DestinationPath $dl -Force
    }

    # Merge every <component>-windows-x86_64-... folder into one toolkit root.
    Get-ChildItem $dl -Directory | Where-Object { $_.Name -like '*-windows-x86_64-*' } | ForEach-Object {
        foreach ($sub in 'bin', 'include', 'lib', 'nvvm') {
            $src = Join-Path $_.FullName $sub
            if (Test-Path $src) {
                robocopy $src (Join-Path $Root $sub) /E /NFL /NDL /NJH /NJS /NP | Out-Null
            }
        }
    }
    Write-Host "CUDA ready at $Root"
}

$nvcc = Join-Path $Root 'bin\nvcc.exe'
if (-not (Test-Path $nvcc)) { Write-Host "nvcc missing at $nvcc" -ForegroundColor Red; exit 1 }
& $nvcc --version | Select-Object -Last 2
Write-Host "toolkit root: $Root"
