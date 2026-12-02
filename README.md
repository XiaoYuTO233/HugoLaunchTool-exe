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

Windows candidates for on-device acceptance are available in the **Artifacts** section of the successful Windows workflow run for the candidate branch. Download `HugoLaunchTool-candidate-x64` or `HugoLaunchTool-candidate-Win32`. Each contains the standalone EXE, standard ZIP, UIAccess installation ZIP, source commit, and SHA-256 checksums. [Windows workflow runs](https://github.com/XiaoYuTO233/HugoLaunchTool-exe/actions/workflows/windows.yml) · [Verification instructions](docs/HugoLaunchTool.md#候选构件)

The checked-in acceptance bundles preserve the Windows binaries built and tested from `7018d15`. [Verified candidate bundles](prebuilt/candidates/7018d15/)

## Build

On Windows with Visual Studio Build Tools installed, run `build.ps1` from this directory. The prebuilt files are in `prebuilt/windows-x64/`.

See [`docs/HugoLaunchTool.md`](docs/HugoLaunchTool.md) for details.

The candidate source supports manual tray startup with `HugoLaunchTool.exe --gui-tray`. The candidate UIAccess installer can configure silent login startup for the same administrator account used to approve setup. [Current status and acceptance checklist](ToDo.md)
