#include "WinUtils/WinUtils.h"
#include "WinUtils/Logger.h"
#include "WinUtils/StrConvert.h"

#include "LaunchPanel.h"
#include "LaunchMessages.h"
#include "LockWindowDetector.h"
#include "resource.h"

#include <shellapi.h>
#include <windowsx.h>

#include <algorithm>
#include <array>
#include <exception>
#include <mutex>
#include <thread>
#include <utility>
#include <vector>

namespace HugoLaunchTool {

	namespace {
		constexpr UINT kWorkerUpdate = WM_APP + 1;
		constexpr UINT kInitialAction = WM_APP + 2;
		constexpr UINT kTrayEvent = WM_APP + 3;
		constexpr UINT kTrayIconId = 1;
		constexpr UINT_PTR kServiceTimer = 1;
		constexpr UINT kServiceRefreshMs = 3000;
		constexpr std::size_t kHistoryLimit = 16000;
		constexpr wchar_t kLogFileName[] = L"HugoLaunchTool.log";

		enum TrayCommand : UINT { OpenPanel = 1, StopTrayMonitor, ExitPanel };

		struct ActionButton {
			int id;
			PanelAction action;
			const wchar_t* argument;
			const wchar_t* progress;
		};

		constexpr std::array kButtons{
			ActionButton{ IDC_LAUNCH_KILL, PanelAction::Kill, L"--gui-kill", L"正在停止希沃进程…" },
			ActionButton{ IDC_LAUNCH_MONITOR, PanelAction::Monitor, L"--gui-monitor", L"持续监控已启动" },
			ActionButton{ IDC_LAUNCH_RESTART, PanelAction::Restart, L"--gui-restart", L"正在重启希沃服务…" },
			ActionButton{ IDC_LAUNCH_START, PanelAction::Start, L"--gui-start", L"正在启动希沃服务…" }
		};

		constexpr std::array kLayoutControls{
			IDC_LAUNCH_STATUS_GROUP, IDC_LAUNCH_PERMISSION, IDC_LAUNCH_SERVICE,
			IDC_LAUNCH_MONITOR_STATUS, IDC_LAUNCH_SUMMARY, IDC_LAUNCH_DETAILS_LABEL,
			IDC_LAUNCH_DETAILS, IDC_LAUNCH_OPEN_LOG, IDC_LAUNCH_STARTUP, IDC_LAUNCH_KILL,
			IDC_LAUNCH_MONITOR, IDC_LAUNCH_RESTART, IDC_LAUNCH_START, IDC_LAUNCH_DIAGNOSE_WINDOWS
		};

		bool IsServiceAction(PanelAction action) {
			return action == PanelAction::Start || action == PanelAction::Restart;
		}

		OperationMessage ExceptionMessage(const std::exception& error) {
			return { L"操作失败", WinUtils::ConvertString<std::wstring>(error.what()), true };
		}

		enum class UpdateKind { MonitorReport, ActionComplete, ServiceStatus, WindowDiagnostics };

		struct WorkerUpdate {
			UpdateKind kind;
			OperationMessage message;
			std::optional<ServiceStatusResult> status;
		};

		class Panel {
		public:
			int Run(HINSTANCE instance, int showCommand, PanelAction initialAction) {
				const HWND window = CreateDialogParamW(instance, MAKEINTRESOURCEW(IDD_LAUNCH_PANEL), nullptr,
					DialogProc, reinterpret_cast<LPARAM>(this));
				if (!window) {
					const DWORD error = GetLastError();
					const auto message = L"无法打开图形面板（Windows 错误码 " + std::to_wstring(error) + L"）";
					MessageBoxW(nullptr, message.c_str(), L"HugoLaunchTool", MB_OK | MB_ICONERROR);
					return 1;
				}

				ShowWindow(window, showCommand == SW_HIDE ? SW_SHOWNORMAL : showCommand);
				if (initialAction != PanelAction::None) {
					PostMessageW(window, kInitialAction, static_cast<WPARAM>(initialAction), 0);
				}

				MSG message{};
				BOOL received = 0;
				while ((received = GetMessageW(&message, nullptr, 0, 0)) > 0) {
					if (!IsDialogMessageW(window, &message)) {
						TranslateMessage(&message);
						DispatchMessageW(&message);
					}
				}
				return received < 0 ? 1 : static_cast<int>(message.wParam);
			}

		private:
			static INT_PTR CALLBACK DialogProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam) {
				auto* panel = reinterpret_cast<Panel*>(GetWindowLongPtrW(window, DWLP_USER));
				if (message == WM_INITDIALOG) {
					panel = reinterpret_cast<Panel*>(lParam);
					SetWindowLongPtrW(window, DWLP_USER, reinterpret_cast<LONG_PTR>(panel));
					panel->window_ = window;
				}
				return panel ? panel->HandleMessage(message, wParam, lParam) : FALSE;
			}

			INT_PTR HandleMessage(UINT message, WPARAM wParam, LPARAM lParam) {
				if (taskbarCreatedMessage_ && message == taskbarCreatedMessage_) {
					if (!closing_ && trayRegistered_) {
						trayRegistered_ = false;
						if (!EnsureTrayIcon() && hiddenToTray_) ShowTrayFailure();
					}
					return TRUE;
				}
				switch (message) {
				case WM_INITDIALOG:
					Initialize();
					return TRUE;
				case WM_COMMAND:
					return HIWORD(wParam) == BN_CLICKED && HandleCommand(LOWORD(wParam));
				case WM_CLOSE:
					ConfirmClose();
					return TRUE;
				case WM_ACTIVATE:
					if (LOWORD(wParam) != WA_INACTIVE && !closing_) ShowStartupButton(QueryStartupRegistration());
					return FALSE;
				case WM_DESTROY:
					KillTimer(window_, kServiceTimer);
					if (trayRegistered_) Shell_NotifyIconW(NIM_DELETE, &trayIcon_);
					PostQuitMessage(0);
					return TRUE;
				case WM_SIZE:
					if (wParam == SIZE_MINIMIZED) MinimizeToTray();
					else Resize(LOWORD(lParam), HIWORD(lParam));
					return TRUE;
				case WM_GETMINMAXINFO:
					if (!initialDpi_) return FALSE;
					SetMinimumSize(*reinterpret_cast<MINMAXINFO*>(lParam));
					return TRUE;
				case WM_TIMER:
					if (wParam != kServiceTimer) return FALSE;
					ApplyUpdates();
					if (hiddenToTray_ && !closing_) RefreshTrayTooltip();
					if (!closing_) RefreshServiceStatus();
					return TRUE;
				case kWorkerUpdate:
					ApplyUpdates();
					return TRUE;
				case kTrayEvent:
					HandleTrayEvent(wParam, lParam);
					return TRUE;
				case kInitialAction:
					if (elevated_) SelectAction(static_cast<PanelAction>(wParam));
					else AppendActivity({ L"未取得管理员权限", L"请重新选择要执行的操作。", true });
					return TRUE;
				}
				return FALSE;
			}

			void Initialize() {
				const HICON icon = LoadIconW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(IDI_ICON1));
				SendMessageW(window_, WM_SETICON, ICON_BIG, reinterpret_cast<LPARAM>(icon));
				SendMessageW(window_, WM_SETICON, ICON_SMALL, reinterpret_cast<LPARAM>(icon));
				trayIcon_.cbSize = sizeof(trayIcon_);
				trayIcon_.hWnd = window_;
				trayIcon_.uID = kTrayIconId;
				trayIcon_.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP | NIF_SHOWTIP;
				trayIcon_.uCallbackMessage = kTrayEvent;
				trayIcon_.hIcon = icon;
				taskbarCreatedMessage_ = RegisterWindowMessageW(L"TaskbarCreated");
				if (taskbarCreatedMessage_) ChangeWindowMessageFilterEx(window_, taskbarCreatedMessage_, MSGFLT_ALLOW, nullptr);
				ChangeWindowMessageFilterEx(window_, kTrayEvent, MSGFLT_ALLOW, nullptr);
				GetClientRect(window_, &initialClient_);
				GetWindowRect(window_, &initialWindow_);
				initialDpi_ = GetDpiForWindow(window_);
				for (std::size_t i = 0; i < kLayoutControls.size(); ++i) {
					auto& position = initialControls_[i];
					GetWindowRect(GetDlgItem(window_, kLayoutControls[i]), &position);
					MapWindowPoints(HWND_DESKTOP, window_, reinterpret_cast<POINT*>(&position), 2);
				}
				elevated_ = WinUtils::IsCurrentProcessAdmin();
				ShowStartupButton(QueryStartupRegistration());
				RefreshControls();
				SetTimer(window_, kServiceTimer, kServiceRefreshMs, nullptr);
				RefreshServiceStatus();
			}

			void SetTrayTooltip() {
				std::wstring_view tip = L"HugoLaunchTool · 监控已停止";
				if (closing_) tip = L"HugoLaunchTool · 正在退出";
				else if (stoppingMonitor_) tip = L"HugoLaunchTool · 正在停止监控";
				else if (active_ == PanelAction::Monitor) {
					tip = monitorFailed_ ? L"HugoLaunchTool · 监控运行中（有失败）" : L"HugoLaunchTool · 监控运行中";
				}
				else if (monitorFailed_) tip = L"HugoLaunchTool · 监控异常结束";
				*std::ranges::copy(tip, trayIcon_.szTip).out = L'\0';
			}

			bool EnsureTrayIcon() {
				if (!trayIcon_.hIcon) return false;
				SetTrayTooltip();
				if (trayRegistered_ && Shell_NotifyIconW(NIM_MODIFY, &trayIcon_)) return true;
				trayRegistered_ = Shell_NotifyIconW(NIM_ADD, &trayIcon_) || Shell_NotifyIconW(NIM_MODIFY, &trayIcon_);
				if (trayRegistered_) {
					trayIcon_.uVersion = NOTIFYICON_VERSION_4;
					trayVersion4_ = Shell_NotifyIconW(NIM_SETVERSION, &trayIcon_);
				}
				return trayRegistered_;
			}

			void RefreshTrayTooltip() {
				if (trayRegistered_ && !EnsureTrayIcon() && hiddenToTray_ && !closing_) ShowTrayFailure();
			}

			void ShowTrayFailure() {
				RestorePanel();
				AppendActivity({ L"无法使用系统托盘", L"系统托盘图标注册失败，已显示窗口。", true });
			}

			void MinimizeToTray() {
				if (closing_ || hiddenToTray_) return;
				if (!EnsureTrayIcon()) {
					ShowTrayFailure();
					return;
				}
				hiddenToTray_ = true;
				ShowWindow(window_, SW_HIDE);
			}

			void RestorePanel() {
				hiddenToTray_ = false;
				ShowWindow(window_, IsIconic(window_) ? SW_RESTORE : SW_SHOW);
				SetForegroundWindow(window_);
			}

			bool CanStopMonitor() const {
				return active_ == PanelAction::Monitor && !stoppingMonitor_ && !closing_ && !choosingAction_;
			}

			void HandleTrayEvent(WPARAM wParam, LPARAM lParam) {
				if (!trayRegistered_ || closing_ || choosingAction_) return;
				const auto icon = trayVersion4_ ? HIWORD(lParam) : wParam;
				if (icon != kTrayIconId) return;
				const UINT event = LOWORD(lParam);
				if (event == WM_LBUTTONDBLCLK || event == NIN_SELECT || event == NIN_KEYSELECT) {
					RestorePanel();
				}
				else if (trayVersion4_ ? event == WM_CONTEXTMENU : event == WM_RBUTTONUP) {
					POINT anchor{ GET_X_LPARAM(wParam), GET_Y_LPARAM(wParam) };
					if (!trayVersion4_ || (anchor.x == -1 && anchor.y == -1)) GetCursorPos(&anchor);
					ShowTrayMenu(anchor);
				}
			}

			void ShowTrayMenu(POINT anchor) {
				const HMENU menu = CreatePopupMenu();
				if (!menu) {
					RestorePanel();
					AppendActivity({ L"无法打开托盘菜单", L"可在面板中停止监控或退出。", true });
					return;
				}
				AppendMenuW(menu, MF_STRING, OpenPanel, L"打开面板");
				AppendMenuW(menu, MF_STRING | (CanStopMonitor() ? MF_ENABLED : MF_GRAYED), StopTrayMonitor, L"停止监控");
				AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
				AppendMenuW(menu, MF_STRING, ExitPanel, L"退出");
				SetMenuDefaultItem(menu, OpenPanel, FALSE);
				SetForegroundWindow(window_);
				const UINT command = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_NONOTIFY | TPM_RIGHTBUTTON,
					anchor.x, anchor.y, 0, window_, nullptr);
				PostMessageW(window_, WM_NULL, 0, 0);
				DestroyMenu(menu);
				if (command == OpenPanel) RestorePanel();
				else if (command == StopTrayMonitor && CanStopMonitor()) StopMonitor();
				else if (command == ExitPanel) BeginClose();
				else if (!command && trayRegistered_) Shell_NotifyIconW(NIM_SETFOCUS, &trayIcon_);
			}

			void SetMinimumSize(MINMAXINFO& dimensions) const {
				const UINT dpi = GetDpiForWindow(window_);
				dimensions.ptMinTrackSize.x = MulDiv(initialWindow_.right - initialWindow_.left, dpi, initialDpi_);
				dimensions.ptMinTrackSize.y = MulDiv(initialWindow_.bottom - initialWindow_.top, dpi, initialDpi_);
			}

			void Resize(int width, int height) {
				if (!initialDpi_) return;
				const UINT dpi = GetDpiForWindow(window_);
				const auto scale = [this, dpi](int size) { return MulDiv(size, dpi, initialDpi_); };
				const int dx = (std::max)(0, width - scale(initialClient_.right));
				const int dy = (std::max)(0, height - scale(initialClient_.bottom));
				for (std::size_t i = 0; i < kLayoutControls.size(); ++i) {
					const int id = kLayoutControls[i];
					const auto& base = initialControls_[i];
					int x = scale(base.left);
					int y = scale(base.top);
					int controlWidth = scale(base.right - base.left);
					int controlHeight = scale(base.bottom - base.top);
					const auto button = std::ranges::find(kButtons, id, &ActionButton::id);
					if (button != kButtons.end()) {
						const auto column = static_cast<int>(button - kButtons.begin());
						const auto columns = static_cast<int>(kButtons.size());
						x += dx * column / columns;
						controlWidth += dx * (column + 1) / columns - dx * column / columns;
					}
					else if (id == IDC_LAUNCH_OPEN_LOG) {
						x += dx;
						y += dy;
					}
					else if (id == IDC_LAUNCH_STARTUP || id == IDC_LAUNCH_DIAGNOSE_WINDOWS) {
						y += dy;
					}
					else {
						controlWidth += dx;
						if (id == IDC_LAUNCH_DETAILS) controlHeight += dy;
					}
					MoveWindow(GetDlgItem(window_, id), x, y, controlWidth, controlHeight, TRUE);
				}
			}

			bool HandleCommand(int command) {
				if (command == IDCANCEL) {
					ConfirmClose();
					return true;
				}
				if (command == IDC_LAUNCH_OPEN_LOG) {
					OpenLog();
					return true;
				}
				if (command == IDC_LAUNCH_STARTUP) {
					ToggleStartupRegistration();
					return true;
				}
				if (command == IDC_LAUNCH_DIAGNOSE_WINDOWS) {
					DiagnoseWindows();
					return true;
				}
				const auto button = std::ranges::find(kButtons, command, &ActionButton::id);
				if (button == kButtons.end()) return false;
				SelectAction(button->action);
				return true;
			}

			void SelectAction(PanelAction action) {
				if (closing_ || stoppingMonitor_ || choosingAction_) return;
				if (active_ == PanelAction::Monitor) {
					if (action == PanelAction::Monitor) StopMonitor();
					else if (IsServiceAction(action)) {
						choosingAction_ = true;
						const int choice = MessageBoxW(window_, L"执行此操作前需要停止监控。是否继续？",
							L"希沃服务", MB_OKCANCEL | MB_ICONQUESTION | MB_DEFBUTTON2);
						choosingAction_ = false;
						if (choice == IDOK && !closing_) {
							if (active_ == PanelAction::Monitor) {
								queued_ = action;
								StopMonitor();
							}
							else if (active_ == PanelAction::None) StartAction(action);
						}
					}
					return;
				}
				if (active_ != PanelAction::None) return;
				const auto button = std::ranges::find(kButtons, action, &ActionButton::action);
				if (button == kButtons.end()) return;
				if (!elevated_) {
					choosingAction_ = true;
					RefreshControls();
					const auto elevation = RequestAdministrator(button->argument, window_);
					choosingAction_ = false;
					if (elevation.status == ElevationStatus::Relaunched) {
						BeginClose();
						return;
					}
					if (elevation.error) {
						AppendActivity({ elevation.error->code == ERROR_CANCELLED ? L"已取消管理员授权" : L"管理员授权失败",
							FormatOperationError(*elevation.error), true });
						RefreshControls();
						return;
					}
					elevated_ = true;
				}
				StartAction(action);
			}

			void StartAction(PanelAction action) {
				const auto button = std::ranges::find(kButtons, action, &ActionButton::action);
				if (button == kButtons.end()) return;
				actionLock_.emplace();
				if (const auto& error = actionLock_->Error()) {
					AppendActivity({ error->code == ERROR_BUSY ? L"其他实例正在操作" : L"无法获取操作锁",
						FormatOperationError(*error), true });
					actionLock_.reset();
					RefreshControls();
					return;
				}
				try {
					actionWorker_ = std::jthread([this, action](std::stop_token stopToken) { RunAction(action, stopToken); });
				}
				catch (const std::exception& error) {
					actionLock_.reset();
					AppendActivity(ExceptionMessage(error));
					RefreshControls();
					return;
				}
				active_ = action;
				if (action == PanelAction::Monitor) monitorFailed_ = false;
				if (IsServiceAction(action)) {
					discardPendingStatus_ = statusWorker_.joinable();
					SetDlgItemTextW(window_, IDC_LAUNCH_SERVICE, button->progress);
				}
				AppendActivity({ button->progress, {}, false });
				RefreshControls();
			}

			void RunAction(PanelAction action, std::stop_token stopToken) {
				OperationMessage result;
				std::optional<ServiceStatusResult> status;
				try {
					switch (action) {
					case PanelAction::Kill: result = DescribeProcessResult(StopSeewoProcesses()); break;
					case PanelAction::Start: {
						const auto start = StartSeewoService();
						result = DescribeServiceStart(start);
						if (start.serviceState) status = ServiceStatusResult{ start.serviceState, std::nullopt };
						break;
					}
					case PanelAction::Restart: {
						const auto restart = RestartSeewo();
						result = DescribeRestartResult(restart);
						if (restart.service.serviceState) status = ServiceStatusResult{ restart.service.serviceState, std::nullopt };
						break;
					}
					case PanelAction::Monitor: {
						std::wstring previousReport;
						bool previousFailure = false;
						MonitorSeewoProcesses(stopToken, [&](const ProcessResult& scan) {
							auto report = DescribeProcessResult(scan, false);
							if (previousFailure && !report.failed && report.summary.empty()) report.summary = L"监控已恢复正常";
							previousFailure = report.failed;
							const auto key = report.summary + L"\n" + report.details;
							if (!report.summary.empty() && key != previousReport) {
								Publish({ UpdateKind::MonitorReport, std::move(report), std::nullopt });
							}
							previousReport = key;
						});
						result.summary = L"监控已停止";
						break;
					}
					case PanelAction::None: break;
					}
				}
				catch (const std::exception& error) {
					result = ExceptionMessage(error);
					if (action == PanelAction::Monitor) result.summary = L"监控异常结束";
				}
				Publish({ UpdateKind::ActionComplete, std::move(result), status });
			}

			void StopMonitor() {
				stoppingMonitor_ = true;
				actionWorker_.request_stop();
				RefreshControls();
			}

			void DiagnoseWindows() {
				if (closing_ || diagnosticWorker_.joinable()) return;
				try {
					diagnosticWorker_ = std::jthread([this] {
						OperationMessage message;
						try {
							const auto scan = ScanTopLevelWindows();
							message = { L"窗口检测诊断完成，完整报告请查看日志", FormatWindowDiagnostics(scan),
								scan.enumerationError != ERROR_SUCCESS || scan.dpiError != ERROR_SUCCESS };
						}
						catch (const std::exception& error) { message = ExceptionMessage(error); }
						Publish({ UpdateKind::WindowDiagnostics, std::move(message), std::nullopt });
					});
					AppendActivity({ L"正在检测顶层窗口…", {}, false });
				}
				catch (const std::exception& error) { AppendActivity(ExceptionMessage(error)); }
				RefreshControls();
			}

			void RefreshServiceStatus() {
				if (closing_ || statusWorker_.joinable() || IsServiceAction(active_)) return;
				try {
					statusWorker_ = std::jthread([this] {
						try {
							Publish({ UpdateKind::ServiceStatus, {}, QuerySeewoServiceStatus() });
						}
						catch (const std::exception&) {
							Publish({ UpdateKind::ServiceStatus, {}, std::nullopt });
						}
					});
				}
				catch (const std::exception&) {
					SetDlgItemTextW(window_, IDC_LAUNCH_SERVICE, L"希沃服务：无法读取状态");
				}
			}

			void Publish(WorkerUpdate update) {
				std::lock_guard lock(updatesMutex_);
				const bool needsNotification = updates_.empty();
				updates_.push_back(std::move(update));
				if (needsNotification) PostMessageW(window_, kWorkerUpdate, 0, 0);
			}

			void ApplyUpdates() {
				std::vector<WorkerUpdate> updates;
				{
					std::lock_guard lock(updatesMutex_);
					updates.swap(updates_);
				}
				for (const auto& update : updates) {
					switch (update.kind) {
					case UpdateKind::MonitorReport:
						monitorFailed_ = update.message.failed;
						AppendActivity(update.message);
						RefreshControls();
						break;
					case UpdateKind::ActionComplete:
						FinishAction(update);
						break;
					case UpdateKind::ServiceStatus:
						statusWorker_.join();
						if (std::exchange(discardPendingStatus_, false)) RefreshServiceStatus();
						else if (!IsServiceAction(active_)) ShowServiceStatus(update.status);
						break;
					case UpdateKind::WindowDiagnostics:
						diagnosticWorker_.join();
						AppendActivity(update.message);
						RefreshControls();
						break;
					}
				}
				TryClose();
			}

			void FinishAction(const WorkerUpdate& update) {
				actionWorker_.join();
				actionLock_.reset();
				if (active_ == PanelAction::Monitor) monitorFailed_ = update.message.failed;
				if (update.status) ShowServiceStatus(update.status);
				else if (IsServiceAction(active_)) SetDlgItemTextW(window_, IDC_LAUNCH_SERVICE, L"希沃服务：正在查询");
				active_ = PanelAction::None;
				stoppingMonitor_ = false;
				AppendActivity(update.message);
				RefreshControls();
				const auto next = std::exchange(queued_, PanelAction::None);
				if (!closing_ && next != PanelAction::None && !update.message.failed) StartAction(next);
				else RefreshServiceStatus();
			}

			void ShowServiceStatus(const std::optional<ServiceStatusResult>& status) const {
				std::wstring display = L"希沃服务：";
				if (!status) display += L"无法读取状态";
				else if (!status->error) display += DescribeServiceState(status->serviceState);
				else if (status->error->code == ERROR_SERVICE_DOES_NOT_EXIST) display += L"未安装";
				else display += L"无法读取状态（错误码 " + std::to_wstring(status->error->code) + L"）";
				SetDlgItemTextW(window_, IDC_LAUNCH_SERVICE, display.c_str());
			}

			void RefreshControls() {
				const bool monitoring = active_ == PanelAction::Monitor;
				const bool canSelect = !closing_ && !stoppingMonitor_ && !choosingAction_;
				SetDlgItemTextW(window_, IDC_LAUNCH_PERMISSION,
					elevated_ ? L"权限：管理员" : L"权限：普通用户，执行操作时申请管理员授权");
				SetDlgItemTextW(window_, IDC_LAUNCH_MONITOR_STATUS,
					stoppingMonitor_ ? L"监控：正在停止"
					: monitoring ? (monitorFailed_ ? L"监控：运行中，有操作失败" : L"监控：运行中")
					: monitorFailed_ ? L"监控：异常结束" : L"监控：已停止");
				SetDlgItemTextW(window_, IDC_LAUNCH_MONITOR,
					stoppingMonitor_ ? L"正在停止监控…" : monitoring ? L"停止监控" : L"持续监控");
				for (const auto& button : kButtons) {
					const bool canRun = active_ == PanelAction::None || (monitoring && button.action != PanelAction::Kill);
					EnableWindow(GetDlgItem(window_, button.id), canSelect && canRun);
				}
				EnableWindow(GetDlgItem(window_, IDC_LAUNCH_OPEN_LOG), !closing_);
				EnableWindow(GetDlgItem(window_, IDC_LAUNCH_STARTUP), !closing_);
				EnableWindow(GetDlgItem(window_, IDC_LAUNCH_DIAGNOSE_WINDOWS), !closing_ && !diagnosticWorker_.joinable());
				RefreshTrayTooltip();
			}

			void AppendActivity(const OperationMessage& result) {
				if (result.summary.empty()) return;
				SetDlgItemTextW(window_, IDC_LAUNCH_SUMMARY, result.summary.c_str());
				std::wstring entry = result.summary;
				if (!result.details.empty()) entry += L"\r\n" + result.details;
				if (result.failed) WinUtils::WuLog::Error(entry);
				else WinUtils::WuLog::Info(entry);
				if (!history_.empty()) history_ += L"\r\n\r\n";
				history_ += entry;
				if (history_.size() > kHistoryLimit) {
					const auto firstLine = history_.find(L'\n', history_.size() - kHistoryLimit);
					history_.erase(0, firstLine == std::wstring::npos ? history_.size() - kHistoryLimit : firstLine + 1);
				}
				const HWND details = GetDlgItem(window_, IDC_LAUNCH_DETAILS);
				SetWindowTextW(details, history_.c_str());
				SendMessageW(details, EM_SETSEL, history_.size(), history_.size());
				SendMessageW(details, EM_SCROLLCARET, 0, 0);
			}

			void ShowStartupButton(const StartupStatus& status) const {
				const wchar_t* label = L"开启开机自启动";
				if (status.error) label = L"检查开机自启动";
				else if (status.state == StartupState::Enabled) label = L"关闭开机自启动";
				else if (status.state == StartupState::DifferentPath) label = L"更新开机自启路径";
				SetDlgItemTextW(window_, IDC_LAUNCH_STARTUP, label);
			}

			void ToggleStartupRegistration() {
				if (closing_ || choosingAction_) return;
				const auto before = QueryStartupRegistration();
				ShowStartupButton(before);
				if (before.error) {
					AppendActivity({ L"无法读取开机自启动", FormatOperationError(*before.error), true });
					return;
				}
				const bool enable = before.state != StartupState::Enabled;
				const auto error = SetStartupRegistration(enable);
				const auto after = QueryStartupRegistration();
				ShowStartupButton(after);
				if (error || after.error) {
					AppendActivity({ L"无法确认开机自启动设置", FormatOperationError(error ? *error : *after.error), true });
					return;
				}
				if (after.state != (enable ? StartupState::Enabled : StartupState::Disabled)) {
					AppendActivity({ L"开机自启动设置已变化", L"请确认当前设置后重试。", true });
					return;
				}
				AppendActivity(enable
					? OperationMessage{ L"已设置开机自启动", L"当前 Windows 用户登录后会打开 HugoLaunchTool 面板。", false }
					: OperationMessage{ L"已关闭开机自启动", {}, false });
			}

			void OpenLog() {
				if (closing_) return;
				const auto path = WinUtils::GetCurrentProcessDir() + kLogFileName;
				SHELLEXECUTEINFOW request{};
				request.cbSize = sizeof(request);
				request.fMask = SEE_MASK_FLAG_NO_UI;
				request.hwnd = window_;
				request.lpVerb = L"open";
				request.lpFile = path.c_str();
				request.nShow = SW_SHOWNORMAL;
				if (!ShellExecuteExW(&request)) {
					const DWORD error = GetLastError();
					const auto detail = path + L"\r\nWindows 错误码 " + std::to_wstring(error)
						+ L"：" + WinUtils::GetWindowsErrorMsg(error);
					const bool missing = error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND;
					AppendActivity({ missing ? L"没有找到日志文件" : L"无法打开日志", detail, true });
				}
			}

			void ConfirmClose() {
				if (closing_ || choosingAction_) return;
				if (active_ == PanelAction::Monitor && !stoppingMonitor_) {
					choosingAction_ = true;
					const auto choice = DialogBoxParamW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(IDD_LAUNCH_CLOSE),
						window_, CloseDialogProc, 0);
					choosingAction_ = false;
					if (choice == IDC_LAUNCH_CLOSE_TO_TRAY) MinimizeToTray();
					else if (choice == IDC_LAUNCH_CLOSE_EXIT) BeginClose();
					else if (choice == -1) AppendActivity({ L"无法打开退出选项", L"可最小化到托盘后从托盘菜单退出。", true });
					return;
				}
				BeginClose();
			}

			static INT_PTR CALLBACK CloseDialogProc(HWND dialog, UINT message, WPARAM wParam, LPARAM) {
				if (message == WM_INITDIALOG) return TRUE;
				if (message == WM_CLOSE) {
					EndDialog(dialog, IDCANCEL);
					return TRUE;
				}
				if (message != WM_COMMAND || HIWORD(wParam) != BN_CLICKED) return FALSE;
				const UINT selection = LOWORD(wParam);
				if (selection != IDCANCEL && selection != IDC_LAUNCH_CLOSE_EXIT && selection != IDC_LAUNCH_CLOSE_TO_TRAY) return FALSE;
				EndDialog(dialog, selection);
				return TRUE;
			}

			void BeginClose() {
				if (closing_) return;
				closing_ = true;
				queued_ = PanelAction::None;
				if (active_ == PanelAction::Monitor) StopMonitor();
				else RefreshControls();
				if (actionWorker_.joinable() || statusWorker_.joinable() || diagnosticWorker_.joinable()) {
					SetDlgItemTextW(window_, IDC_LAUNCH_SUMMARY, L"正在等待当前操作完成后退出…");
				}
				TryClose();
			}

			void TryClose() const {
				if (closing_ && !actionWorker_.joinable() && !statusWorker_.joinable() && !diagnosticWorker_.joinable()) DestroyWindow(window_);
			}

			HWND window_ = nullptr;
			NOTIFYICONDATAW trayIcon_{};
			UINT taskbarCreatedMessage_ = 0;
			UINT initialDpi_ = 0;
			RECT initialClient_{};
			RECT initialWindow_{};
			std::array<RECT, kLayoutControls.size()> initialControls_{};
			bool elevated_ = false;
			bool trayRegistered_ = false;
			bool trayVersion4_ = false;
			bool hiddenToTray_ = false;
			bool closing_ = false;
			bool stoppingMonitor_ = false;
			bool monitorFailed_ = false;
			bool choosingAction_ = false;
			bool discardPendingStatus_ = false;
			PanelAction active_ = PanelAction::None;
			PanelAction queued_ = PanelAction::None;
			std::wstring history_;
			std::mutex updatesMutex_;
			std::vector<WorkerUpdate> updates_;
			std::optional<OperationLock> actionLock_;
			std::jthread actionWorker_;
			std::jthread statusWorker_;
			std::jthread diagnosticWorker_;
		};
	}

	std::optional<PanelAction> ParsePanelCommand(std::wstring_view arguments) {
		constexpr std::wstring_view whitespace = L" \t\r\n";
		const auto first = arguments.find_first_not_of(whitespace);
		if (first == std::wstring_view::npos) return PanelAction::None;
		arguments = arguments.substr(first, arguments.find_last_not_of(whitespace) - first + 1);
		if (arguments.size() >= 2 && arguments.front() == L'"' && arguments.back() == L'"') {
			arguments.remove_prefix(1);
			arguments.remove_suffix(1);
		}
		if (arguments == L"--gui") return PanelAction::None;
		const auto button = std::ranges::find_if(kButtons,
			[arguments](const ActionButton& entry) { return arguments == entry.argument; });
		if (button != kButtons.end()) return button->action;
		return std::nullopt;
	}

	int RunLaunchPanel(HINSTANCE instance, int showCommand, PanelAction initialAction) {
		Panel panel;
		return panel.Run(instance, showCommand, initialAction);
	}

}
