# HugoLaunchTool

[English](README.en.md)

HugoLaunchTool 是 Windows 上的希沃进程与服务管理工具，提供图形面板和命令行。它可以启动或重启希沃核心服务、单次结束指定进程，也可以由用户手动开启持续监控。检测到符合条件的「希沃管家」全屏窗口时，面板可通过悬浮球展开。运行状态和诊断结果显示在界面或控制台中，无需查找日志文件。

本项目的部分源码来自开源项目 HugoProgs。 [HugoProgs 上游仓库](https://github.com/HugoWidget/HugoProgs)

## 下载

| Windows | 独立 EXE | 便携 ZIP | UIAccess 一键安装包 |
| --- | --- | --- | --- |
| x64 | [EXE](https://github.com/XiaoYuTO233/HugoLaunchTool-exe/raw/refs/heads/main/prebuilt/windows-x64/HugoLaunchTool.exe) | [ZIP](https://github.com/XiaoYuTO233/HugoLaunchTool-exe/raw/refs/heads/main/prebuilt/windows-x64/HugoLaunchTool-x64.zip) | [UIAccess ZIP](https://github.com/XiaoYuTO233/HugoLaunchTool-exe/raw/refs/heads/main/prebuilt/windows-x64/HugoLaunchTool-UIAccess-x64.zip) |
| Win32 | [EXE](https://github.com/XiaoYuTO233/HugoLaunchTool-exe/raw/refs/heads/main/prebuilt/windows-win32/HugoLaunchTool.exe) | [ZIP](https://github.com/XiaoYuTO233/HugoLaunchTool-exe/raw/refs/heads/main/prebuilt/windows-win32/HugoLaunchTool-Win32.zip) | [UIAccess ZIP](https://github.com/XiaoYuTO233/HugoLaunchTool-exe/raw/refs/heads/main/prebuilt/windows-win32/HugoLaunchTool-UIAccess-Win32.zip) |

完整解压 UIAccess ZIP 后双击「双击安装.cmd」，按提示确认管理员授权和首次本机证书信任。脚本会在本机签名并安装面板和登录启动器，创建快捷方式并打开面板。使用发起安装的同一管理员账户授权时，会为该账户配置登录后静默进入托盘。手动静默启动可用 `HugoLaunchTool.exe --gui-tray`。 [安装说明](docs/HugoLaunchTool.md#uiaccess-获取与安装)

下载文件与验收候选包中的程序和安装包一致。 [x64 构建记录与 SHA-256](prebuilt/windows-x64/BUILD.txt) · [Win32 构建记录与 SHA-256](prebuilt/windows-win32/BUILD.txt) · [验收记录](ToDo.md#验收清单)

## 构建和使用

在安装了 Visual Studio 2022 或 Visual Studio Build Tools 2022、MSVC v143 与 Windows SDK 的 Windows 上，运行 `build.ps1` 构建 x64 版本。构建 32 位版本时加上 `-Platform Win32`，构建 UIAccess 安装包时加上 `-UIAccess`。 [完整使用说明](docs/HugoLaunchTool.md)
