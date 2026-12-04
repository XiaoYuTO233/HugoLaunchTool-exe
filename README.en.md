# HugoLaunchTool

[简体中文](README.md)

HugoLaunchTool is a Windows desktop panel for managing Seewo services and processes. It includes a command-line interface, a floating button for Seewo lock screens, and silent tray startup. The repository contains the C++ source, WinUtils dependencies, build script, and prebuilt x64 and Win32 downloads.

Status and diagnostics stay in the current application or console window; no log files are written.

Parts of this project's source code come from the open-source HugoProgs project. [HugoProgs upstream repository](https://github.com/HugoWidget/HugoProgs)

## Download

| Windows | Standalone EXE | Portable ZIP | One-click UIAccess installer |
| --- | --- | --- | --- |
| x64 | [EXE](https://github.com/XiaoYuTO233/HugoLaunchTool-exe/raw/refs/heads/main/prebuilt/windows-x64/HugoLaunchTool.exe) | [ZIP](https://github.com/XiaoYuTO233/HugoLaunchTool-exe/raw/refs/heads/main/prebuilt/windows-x64/HugoLaunchTool-x64.zip) | [UIAccess ZIP](https://github.com/XiaoYuTO233/HugoLaunchTool-exe/raw/refs/heads/main/prebuilt/windows-x64/HugoLaunchTool-UIAccess-x64.zip) |
| Win32 | [EXE](https://github.com/XiaoYuTO233/HugoLaunchTool-exe/raw/refs/heads/main/prebuilt/windows-win32/HugoLaunchTool.exe) | [ZIP](https://github.com/XiaoYuTO233/HugoLaunchTool-exe/raw/refs/heads/main/prebuilt/windows-win32/HugoLaunchTool-Win32.zip) | [UIAccess ZIP](https://github.com/XiaoYuTO233/HugoLaunchTool-exe/raw/refs/heads/main/prebuilt/windows-win32/HugoLaunchTool-UIAccess-Win32.zip) |

Extract the UIAccess ZIP completely and double-click **双击安装.cmd**. After administrator approval and first-time local certificate consent, setup signs and installs the panel and login launcher, creates shortcuts, and opens the panel. When the initiating account also authorizes installation as an administrator, setup configures silent startup at login. Use `HugoLaunchTool.exe --gui-tray` for manual tray startup. [Installation guide](docs/HugoLaunchTool.md#uiaccess-获取与安装)

These downloads match the binaries and packages provided for acceptance. [x64 build record and SHA-256](prebuilt/windows-x64/BUILD.txt) · [Win32 build record and SHA-256](prebuilt/windows-win32/BUILD.txt) · [Acceptance record](ToDo.md#验收清单)

## Build

On Windows with Visual Studio 2022 Build Tools, MSVC v143, and a Windows SDK installed, run `build.ps1` from this directory. Use `-Platform Win32` for 32-bit builds and `-UIAccess` to build the installer. [Full documentation](docs/HugoLaunchTool.md)
