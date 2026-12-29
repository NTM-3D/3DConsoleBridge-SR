> [!IMPORTANT]
> **This project has moved to [3DConsoleBridge](https://github.com/NTM-3D/3DConsoleBridge).**
> One program there now covers glasses-free displays, AR glasses and 3D TVs, with automatic 3D detection and custom capture card firmware. This repository is archived and no longer updated.

# 3DConsoleBridge-SR

3DConsoleBridge-SR is a project that lets you play native 3D console games (from PS3, PS4, Xbox 360, etc.) and outputs through LeiaSR weaving for compatible Leia displays.

See: https://github.com/NTM-3D/3DConsoleBridge.

## Features

- **Input Formats**: Frame Packing, Half Side-by-Side, and Half Top-and-Bottom
- **LeiaSR Weave Output**: Uses SR DX11 weaver output instead of fixed SBS output
- **Real-time Stereo Processing**: Direct3D 11 GPU-accelerated stereoscopic transformations
- **Performance Overlay**: Live FPS and latency monitoring with a minimalist overlay display
- **Hardware Accelerated Rendering**: Leverages GPU for fast video processing and stereo conversion

## System Requirements

- Windows 10 or later
- DirectX 11 compatible GPU
- LeiaSR runtime
- Leia SR display and running SR service

## Screenshots
**Menu:**  
![Menu](Images/menu.png)  

## Building

### Prerequisites

- Windows 10 or later
- CMake 3.25 or higher
- Microsoft Visual Studio with MSVC toolchain
- LeiaSR SDK installed
- `LEIASR_SDKROOT` environment variable set to your LeiaSR SDK root

### Quick Build (Recommended)

```bat
build.bat
```

For a clean build:

```bat
build.bat -clean
```

The build script configures and builds Release output.

Executable output:

`build/Release/3DConsoleBridge-SR.exe`

## Usage

1. **Start the Application**: Run `3DConsoleBridge-SR.exe`
2. **Configure Capture Device**: Select your capture device from the dropdown
3. **Choose Format**: Select the input stereoscopic format and resolution
4. **Start Capture**: Click the START button to begin capturing

### Keyboard Shortcuts

- **1**: Toggle bypass mode (disables stereoscopic transformation)
- **2**: Toggle performance overlay visibility
- **ESC**: Stop capture

### Stereoscopic Transformation

The application supports three stereoscopic formats:

- **Frame Packing**: Left and right images stacked vertically with blanking lines
- **Half Side-by-Side (Half SBS)**: Left and right images scaled to half width side-by-side
- **Half Top-and-Bottom (Half TAB)**: Left and right images scaled to half height top-to-bottom

All transformations are GPU-accelerated using HLSL pixel shaders.

## Performance Overlay

The performance overlay displays:
- **Input FPS**: Capture device frame rate
- **Output FPS**: Display output frame rate
- **Latency**: End-to-end latency in milliseconds

## Credits

This project uses the following libraries and technologies:

- [Dear ImGui](https://github.com/ocornut/imgui)
- [Direct3D 11](https://learn.microsoft.com/windows/win32/direct3d11/atlv-using-direct3d-11)
- [Windows Media Foundation](https://learn.microsoft.com/windows/win32/medfound/media-foundation-sdk)
- LeiaSR SDK (`simulatedreality`, `srDirectX`)

---

For troubleshooting or questions, open an issue in this repository.