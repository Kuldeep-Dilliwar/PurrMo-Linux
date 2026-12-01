# PurrMo — Linux GPU Optical-Flow Slow-Motion & High-FPS Studio

PurrMo is a native Linux C++17 / Qt 6 desktop video studio that weaves smooth intermediate frames using bidirectional pyramidal DIS optical flow across **any GPU vendor or CPU**—NVIDIA CUDA, AMD Radeon, Intel Arc / Iris, or portable multi-core CPU—while pairing with your system's hardware H.264 encoder (`NVENC`, `VA-API`, `QSV`, or `libx264`).

> Pure Linux desktop repository: self-contained CMake/Makefile project with zero external mobile build dependencies.

---

## Quick Start (`make install`)

```bash
git clone https://github.com/Kuldeep-Dilliwar/PurrMo-Linux.git
cd PurrMo-Linux

# 1. Install system dependencies (Arch, Ubuntu/Debian, Fedora, or openSUSE)
make deps

# 2. Build & run verification tests
make
make test

# 3. Install system-wide (/usr/local/bin/purrmo + app launcher + icon)
sudo make install
```

Prefer a rootless single-user install in `~/.local`?

```bash
make install PREFIX="$HOME/.local"
```

To remove PurrMo cleanly:

```bash
sudo make uninstall
# or for rootless install:
make uninstall PREFIX="$HOME/.local"
```

---

## Multi-GPU & CPU Architecture

PurrMo separates **Optical Flow / Frame Warping** from **H.264 Encoding**, probing hardware capabilities automatically at startup and falling through tiers gracefully:

| Tier | Optical Flow & Frame Warp | Video Decode / Encode | Best For |
| :--- | :--- | :--- | :--- |
| **1. NVIDIA CUDA** | `CudaRenderEngine` (CUDA DIS + NV12 warp kernel) | NVDEC zero-copy + `h264_nvenc` (`AV_PIX_FMT_CUDA`) | NVIDIA GPUs when built with CUDA Toolkit |
| **2. Universal GPU** | `GlComputeRenderEngine` (OpenGL 4.3+ Compute Shaders, offscreen or Wayland/X11) | Multi-thread decode + `h264_nvenc` / `h264_vaapi` / `h264_qsv` | AMD Radeon, Intel Arc/Iris, NVIDIA without CUDA SDK |
| **3. Portable CPU** | `CpuRenderEngine` (persistent C++17 `RowParallelTeam`) | Multi-thread decode + `libx264` | Headless servers, VMs, software rasterizers (`llvmpipe`) |

Even without the multi-gigabyte CUDA Toolkit installed at compile time, PurrMo builds cleanly (`PURRMO_HAS_CUDA=0`) and still runs GPU-accelerated OpenGL 4.3 Compute optical flow on AMD, Intel, and NVIDIA cards.

---

## Features & Quality Policy

- **Speed Presets**: `1x` FPS Boost (`60 / 120 / 240 fps`), `0.5x` (`2x` slower), `0.25x` (`4x` slower), `0.125x` (`8x` slower).
- **Zero-Compromise Original Quality**: Selecting **Original** retains native resolution and full `0.30 bpp` target bitrate (up to 80 Mbps), alongside **Full HD** (`1080p`) and **Compact** (`720p`) presets.
- **Hardware FPS Guardrails**: Automatically probes per-resolution (`720p` / `1080p` / `4K`) encoder limits so exports stay crisp and hardware-accelerated.
- **Frame-Locked Audio**: Preserves original audio on `1x` FPS boost or stretches slow-motion audio smoothly with FFmpeg `atempo`.
- **Single-Instance & Background Queue**: Drag-and-drop or open videos from your file manager; queue multiple clips with desktop notifications via D-Bus.

---

## Build Options & Backend Overrides

| Flag / Environment Variable | Purpose |
| :--- | :--- |
| `make CMAKE_FLAGS=-DPURRMO_ENABLE_CUDA=OFF` | Force-disable CUDA even when `nvcc` is installed (OpenGL Compute + CPU build) |
| `make CMAKE_FLAGS=-DPURRMO_CUDA_PORTABLE=ON` | Build portable multi-architecture CUDA SASS/PTX (`75;80;86;89`) for distribution packages |
| `PURRMO_FORCE_BACKEND=cuda\|gl\|cpu` | Override optical-flow engine at runtime |
| `PURRMO_FORCE_ENCODER=nvenc\|vaapi\|qsv\|x264` | Override H.264 encoder at runtime |

---

## Arch Linux Package (`PKGBUILD`)

```bash
cd pkgbuild
makepkg -si
```

If CUDA Toolkit (`cuda`) is installed on your Arch system, `makepkg` automatically enables CUDA support; on AMD/Intel systems without `cuda`, it builds cleanly with OpenGL 4.3 Compute + VA-API.

---

## Automated Verification Suite

PurrMo ships an offline unit and hardware integration suite covering optical flow motion recovery (CUDA / OpenGL 4.3 Compute / CPU), bitrate & resolution helpers, corrupted-PTS clamping, audio passthrough/stretch muxing, render queueing, and offscreen QML UI verification:

```bash
make test
```

## License

Licensed under the terms of the [LICENSE](LICENSE) file.
