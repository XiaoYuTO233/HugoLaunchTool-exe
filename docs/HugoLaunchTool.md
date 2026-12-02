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
- 工作状态与诊断仅显示在当前面板或命令行窗口中，不导出日志文件，退出后不保留运行记录。

## 核心功能

- **启动服务**（`start`）尝试启动 `SeewoCoreService` 并确认服务状态。
- **持续监控**（`stop`）以 1 秒间隔检查并终止指定的希沃进程。图形面板通过同一个按钮停止监控，命令行模式通过按键停止。
- **单次终止进程**（`kill`）执行一轮进程处理。
- **重启服务**（`restart`）先处理目标进程，再尝试启动核心服务，并分别报告两个阶段的结果。
- **高 DPI 适配**：启用 Per-Monitor DPI Awareness V2，界面在高分屏下显示正常；
- **锁屏悬浮球**：自动检测标题为「希沃管家」的全屏窗口，显示可拖动的悬浮球，点击展开操作面板；
- **窗口内状态**：操作结果、失败细节和窗口诊断保留在当前窗口内，不写入磁盘日志。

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
| `--diagnose-windows` | 单次枚举顶层窗口并生成诊断报告，无需管理员权限          |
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

### 锁屏期间的悬浮球

面板底部的「锁屏时自动显示悬浮球」默认开启，设置按当前 Windows 用户保存。

| 场景或操作 | 行为 |
| --- | --- |
| 没有检测到锁屏 | 保持现有面板、最小化到托盘及关闭确认逻辑 |
| 锁屏出现 | 收起面板，显示直径约 48 DIP 的置顶悬浮球 |
| 点击悬浮球 | 隐藏球，展开并置顶面板 |
| 拖动悬浮球 | 移动位置并保存，拖动结束不会展开面板 |
| 锁屏期间最小化面板 | 收起面板，恢复悬浮球 |
| 锁屏期间点击面板 × | 停止监控并退出整个实例，不弹出托盘选择框；正在执行的操作完成后退出 |
| 锁屏消失 | 隐藏球、撤销自动置顶，恢复进入锁屏前的面板或托盘状态 |
| 关闭自动悬浮球选项 | 立即恢复普通模式 |

后台每 500 毫秒进行一次轻量检测，标题必须精确等于「希沃管家」，且窗口可见、未最小化、未被 DWM 隐藏并覆盖所在显示器。检测失败时保留当前模式；连续约 1 秒未发现目标后才恢复普通模式，减少锁屏窗口重建引起的闪烁。锁屏持续存在时，不会反复覆盖用户选择的球或面板状态。

悬浮球限制在锁屏所在显示器内。面板展开时会移到该显示器；锁屏期间手动移动或调整面板后，会保留调整结果。后台检测不依赖进程终止监控，也不需要管理员权限；执行原有进程或服务操作时仍会申请管理员授权。

功能作用于普通桌面上的希沃应用窗口。窗口标题只是识别依据，需要在实际希沃版本上验证；普通置顶与前台焦点受 Windows 窗口规则影响，不能覆盖 Windows 登录或 UAC 安全桌面。

### UIAccess 与置顶层级

窗口底部显示当前进程实际的 UIAccess 标志。「管理员权限」与「UIAccess」是两个不同状态；当前普通 EXE 不会自动获得 UIAccess。若实机锁屏使用了更高的窗口层级，普通 `HWND_TOPMOST` 可能无法覆盖它。

Windows 的正规 UIAccess 部署要求清单声明、目标电脑信任的 Authenticode 代码签名，以及 Program Files 等受保护安装目录；仅以管理员运行或改动清单不等于已经开启。微软将 UIAccess 用于辅助功能场景，不能据此覆盖 Windows 登录或 UAC 安全桌面。详见 [Windows UIAccess 说明](https://learn.microsoft.com/en-us/windows/win32/winauto/uiauto-securityoverview)。

HugoLock 的无证书实现使用不同的运行时路径：先要求管理员权限，再调用 `UIAccess::RequireUIAccess()` 创建具有 UIAccess 标志的进程令牌并重启自身，然后执行置顶逻辑。当前 HugoLaunchTool 仅显示实际标志，尚未接入这条权限获取路径。参考 [HugoLock 启动流程](https://github.com/HugoWidget/HugoProgs/blob/master/src/HugoLock/HugoLock.cpp) 与 [HugoUtils UIAccess 实现](https://github.com/HugoWidget/HugoUtils/blob/03862e036180cf2a3065fede72224c9184ae4042/src/WinUtils/UIAccess.cpp)。

## 注意事项

### 窗口检测诊断

点击面板底部的「窗口检测诊断」，或在命令行运行：

```bat
HugoLaunchTool.exe --diagnose-windows
```

程序对当前桌面的顶层窗口进行一次只读扫描，不需要管理员权限，也不会启动或终止希沃进程。面板在后台线程执行扫描，期间仍可操作；结果仅显示在窗口的操作详情中，不创建或追加日志文件，关闭程序后清除。窗口类名仅作诊断信息，不替代标题识别。

诊断报告包含 HWND、PID、标题、窗口类、可获取的进程路径、可见/最小化/置顶/DWM 隐藏状态、窗口矩形、显示器名称和完整屏幕矩形，并说明每个窗口匹配或被排除的原因。无法读取进程路径会记录 Windows 错误码，不会因此排除窗口。程序自身的窗口会被排除且不读取标题。

候选条件是：**窗口标题精确等于「希沃管家」、可见、未最小化、未被 DWM 隐藏，并且覆盖所在显示器**。全屏判断在物理坐标上下文中比较四条边，允许 8 像素误差，支持负坐标副屏。标题不匹配时不会使用窗口类名或进程名替代。候选只是诊断线索，仍需要在实际锁屏出现时确认其归属。

「窗口检测诊断」按钮和 `--diagnose-windows` 命令本身只做一次只读扫描。自动悬浮球使用独立的轻量检测，不会每次读取全部进程路径或生成完整诊断报告。`EnumWindows` 不遍历子窗口，也不能据此读取 Windows 登录或 UAC 安全桌面。扫描失败时报告会明确标记不完整结果；无法切换物理坐标上下文时，全屏结论标为仅供参考。

### 自动测试

在 Visual Studio 2022 开发者终端中运行：

```bat
msbuild tests\WindowDiagnosticsTests.vcxproj /m /p:Configuration=Release /p:Platform=x64
build\tests\x64\WindowDiagnosticsTests.exe
msbuild tests\FloatingBallUiTests.vcxproj /m /p:Configuration=Release /p:Platform=x64
build\tests\x64\FloatingBallUiTests.exe build\x64\Release\HugoLaunchTool.exe
```

诊断测试通过独立进程创建中文标题的全屏、隐藏、最小化、非全屏和不同标题窗口，验证实际跨进程枚举、标题读取和筛选；另检查副屏负坐标、窗口偏移、误差边界、类名不替代标题及失败报告。GUI 测试运行真实程序，检查悬浮球显示、拖动、展开、最小化、锁屏消失后的恢复、设置开关和退出清理；测试会暂时设置自动悬浮球选项，结束时恢复原设置。GitHub Actions 在 Windows 上构建和测试 x64、Win32 两个平台，并提供编译后的 ZIP 构件。

### 运行说明

- 图形面板和命令行共用操作锁。同时只能有一个实例执行进程或服务操作。遇到占用提示时，可以在原面板、托盘或控制台停止监控，或等当前操作完成后重试。
- 已移除「打开日志」入口和日志导出。启动时会尝试删除程序目录内旧版的 `HugoLaunchTool.log`，不会删除其他文件；若因权限不足无法删除，仅在当前窗口提示错误码。

## 许可证

本项目采用 GNU General Public License v3.0 (GPLv3) 许可证开源，详见 LICENSE 文件。
