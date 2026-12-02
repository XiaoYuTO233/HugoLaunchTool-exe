# HugoLaunchTool

[简体中文](README.zh-CN.md)

Windows desktop panel for managing Seewo service processes. The repository includes the full C++ source, vendored WinUtils dependencies, build script, documentation, and prebuilt Windows x64 executable/package.

Status and diagnostics stay in the current application or console window; no log files are written.

## Download

- [Windows x64 EXE](https://github.com/XiaoYuTO233/HugoLaunchTool-exe/raw/refs/heads/main/prebuilt/windows-x64/HugoLaunchTool.exe)
- [Windows x64 ZIP](https://github.com/XiaoYuTO233/HugoLaunchTool-exe/raw/refs/heads/main/prebuilt/windows-x64/HugoLaunchTool-x64.zip), including the executable, guide, and licenses.
- [Windows x64 UIAccess easy installation package](https://github.com/XiaoYuTO233/HugoLaunchTool-exe/raw/refs/heads/main/prebuilt/windows-x64/HugoLaunchTool-UIAccess-x64.zip): extract all files and double-click **双击安装.cmd**. It requests administrator approval and first-time local certificate consent, signs and installs the program, creates desktop/Start Menu shortcuts, and launches it. No command entry or extra download is needed.

The UIAccess deployment package is built with `build.ps1 -UIAccess`. It includes the executable, one-click entry script, `Install-UIAccess.ps1`, quick-start instructions, guide, and licenses; it contains no private signing key. Use the installed shortcut on future starts; certificate trust survives reboots. See the [UIAccess installation guide](docs/HugoLaunchTool.md#uiaccess-获取与安装).

Build provenance and SHA-256 checksums are recorded in [`prebuilt/windows-x64/BUILD.txt`](prebuilt/windows-x64/BUILD.txt).

## Build

On Windows with Visual Studio Build Tools installed, run `build.ps1` from this directory. The prebuilt files are in `prebuilt/windows-x64/`.

See [`docs/HugoLaunchTool.md`](docs/HugoLaunchTool.md) for details.

The current source supports manual tray startup with `HugoLaunchTool.exe --gui-tray`. See [`ToDo.md`](ToDo.md) for development status and login startup plans.
