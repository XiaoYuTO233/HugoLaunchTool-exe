# HugoLaunchTool

Windows desktop panel for managing Seewo service processes. The repository includes the full C++ source, vendored WinUtils dependencies, build script, documentation, and prebuilt Windows x64 executable/package.

Status and diagnostics stay in the current application or console window; no log files are written.

## Download

- [Windows x64 EXE](https://github.com/XiaoYuTO233/HugoLaunchTool-exe/raw/refs/heads/main/prebuilt/windows-x64/HugoLaunchTool.exe)
- [Windows x64 ZIP](https://github.com/XiaoYuTO233/HugoLaunchTool-exe/raw/refs/heads/main/prebuilt/windows-x64/HugoLaunchTool-x64.zip), including the executable, guide, and licenses.
- [Windows x64 UIAccess installation package](https://github.com/XiaoYuTO233/HugoLaunchTool-exe/raw/refs/heads/main/prebuilt/windows-x64/HugoLaunchTool-UIAccess-x64.zip), including the local signing and installation script. Run the script before launching this version.

The UIAccess deployment package is built with `build.ps1 -UIAccess`. It includes `Install-UIAccess.ps1` for explicitly confirmed local signing and protected installation; it contains no private signing key. See the [UIAccess installation guide](docs/HugoLaunchTool.md#uiaccess-获取与安装).

Build provenance and SHA-256 checksums are recorded in [`prebuilt/windows-x64/BUILD.txt`](prebuilt/windows-x64/BUILD.txt).

## Build

On Windows with Visual Studio Build Tools installed, run `build.ps1` from this directory. The prebuilt files are in `prebuilt/windows-x64/`.

See [`docs/HugoLaunchTool.md`](docs/HugoLaunchTool.md) for details.
