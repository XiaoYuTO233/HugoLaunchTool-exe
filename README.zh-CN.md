# HugoLaunchTool

[English](README.md)

HugoLaunchTool 是 Windows 上的希沃进程与服务管理工具，提供图形面板和命令行。它可以启动或重启希沃核心服务、单次结束指定进程，也可以由用户手动开启持续监控。检测到符合条件的「希沃管家」全屏窗口时，面板可通过悬浮球展开。运行状态和诊断结果显示在界面或控制台中，无需查找日志文件。

## 下载

- [Windows x64 EXE](https://github.com/XiaoYuTO233/HugoLaunchTool-exe/raw/refs/heads/main/prebuilt/windows-x64/HugoLaunchTool.exe)
- [Windows x64 ZIP](https://github.com/XiaoYuTO233/HugoLaunchTool-exe/raw/refs/heads/main/prebuilt/windows-x64/HugoLaunchTool-x64.zip)，包含程序、说明和许可证。
- [Windows x64 UIAccess 便捷安装包](https://github.com/XiaoYuTO233/HugoLaunchTool-exe/raw/refs/heads/main/prebuilt/windows-x64/HugoLaunchTool-UIAccess-x64.zip)。完整解压后双击「双击安装.cmd」，按提示确认管理员授权和首次本机证书信任。脚本会签名并安装程序、创建桌面与开始菜单快捷方式，然后打开面板。以后可直接使用安装后的快捷方式。

UIAccess 安装包通过 `build.ps1 -UIAccess` 生成，随包提供安装脚本、使用说明和许可证。签名私钥由目标电脑生成并留在本机，证书信任在重启后继续有效。下载文件的构建来源与 SHA-256 校验值见 [BUILD.txt](prebuilt/windows-x64/BUILD.txt)。安装细节见 [UIAccess 获取与安装](docs/HugoLaunchTool.md#uiaccess-获取与安装)。

实机验收使用 Windows 工作流 **Artifacts** 中的 `HugoLaunchTool-candidate-x64` 或 `HugoLaunchTool-candidate-Win32`。每份构件包含独立 EXE、普通 ZIP、UIAccess 便捷安装 ZIP、源码提交和 SHA-256。 [Windows 工作流运行记录](https://github.com/XiaoYuTO233/HugoLaunchTool-exe/actions/workflows/windows.yml) · [核验说明](docs/HugoLaunchTool.md#候选构件)

本分支也提供已核验的验收包，程序文件来自 `7018d15` 的 Windows 构建。 [候选包下载](prebuilt/candidates/7018d15/)

## 构建和使用

在安装了 Visual Studio 2022 或 Visual Studio Build Tools 2022、MSVC v143 与 Windows SDK 的 Windows 上，运行 `build.ps1` 构建 x64 版本。构建 32 位版本时加上 `-Platform Win32`。

候选版可用 `HugoLaunchTool.exe --gui-tray` 手动静默启动到托盘。使用同一管理员账户授权候选 UIAccess 便捷安装时，也可以自动配置该账户登录后的静默启动。 [完整使用说明](docs/HugoLaunchTool.md) · [开发进度与验收](ToDo.md)
