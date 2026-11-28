# HugoLaunchTool

## 构建与打包

在 Windows 上安装 Visual Studio 2022 或 Visual Studio Build Tools 2022，勾选「使用 C++ 的桌面开发」，并安装 MSVC v143 和 Windows 10 或 Windows 11 SDK。仓库中的 `HugoLaunchTool/` 目录已包含构建所用的 WinUtils 源码、头文件、许可证和图标。

在 `HugoLaunchTool/` 目录运行：

```powershell
powershell.exe -NoProfile -ExecutionPolicy Bypass -File .\build.ps1
```

默认生成 `build/x64/Release/HugoLaunchTool.exe` 和 `dist/HugoLaunchTool-x64.zip`。需要 32 位包时，在命令末尾加上 `-Platform Win32`。也可在 Visual Studio 直接打开 `src/HugoLaunchTool/HugoLaunchTool.vcxproj`，选择 Release 和目标平台构建。

ZIP 包含程序、说明和许可证。将 ZIP 解压到可写目录后双击程序即可打开面板。Release 采用静态 MSVC 运行库，运行端无需另装 Visual C++ Redistributable。希沃服务相关操作依赖本机已有的希沃软件。

WinUtils 取自 [HugoUtils 的固定版本](https://github.com/HugoWidget/HugoUtils/tree/03862e036180cf2a3065fede72224c9184ae4042)，以 MIT 许可证随程序分发。

## 项目简介

- HugoLaunchTool 是 Windows 上的希沃进程与服务管理工具，提供图形面板和命令行入口。执行进程或服务操作时需要管理员授权。
- 所有操作均会写入日志文件 `HugoLaunchTool.log`，便于问题排查。

## 核心功能

- **启动服务**（`start`）尝试启动 `SeewoCoreService` 并确认服务状态。
- **持续监控**（`stop`）以 1 秒间隔检查并终止指定的希沃进程。图形面板通过同一个按钮停止监控，命令行模式通过按键停止。
- **单次终止进程**（`kill`）执行一轮进程处理。
- **重启服务**（`restart`）先处理目标进程，再尝试启动核心服务，并分别报告两个阶段的结果。
- **高 DPI 适配**：启用 Per-Monitor DPI Awareness V2，界面在高分屏下显示正常；
- **日志记录**：基于内置 `Logger` 模块，默认输出到 `HugoLaunchTool.log`。

### 目标进程与服务

| 类型             | 名称                                                         |
| ---------------- | ------------------------------------------------------------ |
| 目标服务         | `SeewoCoreService`                                           |
| 需终止的进程     | `SeewoServiceAssistant.exe`、`SeewoCore.exe`、`SeewoAbility.exe`、`SeewoLauncherGuard.exe` |

## 使用方法

### 前置要求

- 运行环境：Windows 10（1607 或更新）和 Windows 11；
- 权限要求：面板可直接打开，执行操作时会请求管理员授权；
- 依赖说明：无需额外依赖，编译后的可执行文件可直接运行。

### 命令行操作

| 选项            | 说明                                                   |
| --------------- | ------------------------------------------------------ |
| `-start`        | 启动希沃核心服务并确认运行状态                         |
| `-stop`         | 持续监控并终止希沃进程，在控制台按任意键停止，缺少控制台时打开图形面板 |
| `-kill`         | 单次立即终止希沃进程                                   |
| `--restart`     | 单次终止进程后启动希沃核心服务                          |
| `--gui`         | 打开图形面板                                           |
| `--help` / `-h` | 显示帮助信息                                           |

示例：

```bat
:: 启动希沃核心服务
HugoLaunchTool.exe -start

:: 持续监控并终止希沃相关进程（按任意键退出）
HugoLaunchTool.exe -stop

:: 单次终止希沃相关进程
HugoLaunchTool.exe -kill

:: 查看帮助
HugoLaunchTool.exe -h
```

### 图形面板

直接运行 `HugoLaunchTool.exe` 即可打开面板。上方显示当前权限、服务和监控状态。点击操作按钮后，可在下方查看结果、失败细节和 Windows 错误码。

点击窗口底部的「开启开机自启动」后，当前 Windows 用户登录时会自动打开面板。持续监控仍由面板按钮手动开启。再次点击「关闭开机自启动」即可取消。移动程序后，可以点击「更新开机自启路径」。Windows 的启动应用设置也可能影响该条目是否运行。

最小化时，窗口会缩到 Windows 系统托盘，持续监控仍按 1 秒间隔运行。托盘图标会提示监控状态和当前失败，双击可恢复面板，右键可以打开面板、停止监控或退出。

监控期间关闭窗口时，可选择「缩到托盘继续监控」「停止监控并退出」或「取消」。若要启动或重启服务，面板会先请你确认停止监控，再执行服务操作。

## 注意事项

- 图形面板和命令行共用操作锁。同时只能有一个实例执行进程或服务操作。遇到占用提示时，可以在原面板、托盘或控制台停止监控，或等当前操作完成后重试。
- 日志默认以 UTF-8 写入可执行文件目录下的 `HugoLaunchTool.log`，也可通过面板上的「打开日志」查看。

## 许可证

本项目采用 GNU General Public License v3.0 (GPLv3) 许可证开源，详见 LICENSE 文件。
