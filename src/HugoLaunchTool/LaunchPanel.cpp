#include "WinUtils/WinUtils.h"
#include "WinUtils/StrConvert.h"

#include "LaunchPanel.h"
#include "PanelInstance.h"
#include "StartupTask.h"
#include "LaunchMessages.h"
#include "LockWindowDetector.h"
#include "DpiContext.h"
#include "FloatingBall.h"
#include "UiAccessLaunch.h"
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
		constexpr UINT kBallActivate = WM_APP + 4;
		constexpr UINT kBallMoved = WM_APP + 5;
		constexpr UINT kBallExit = WM_APP + 6;
		constexpr UINT kFinishHandoff = WM_APP + 7;
		constexpr UINT kTrayIconId = 1;
		constexpr UINT_PTR kServiceTimer = 1;
		constexpr UINT_PTR kLockTimer = 2;
		constexpr UINT_PTR kTopmostTimer = 3;
		constexpr UINT_PTR kTrayStartupTimer = 4;
		constexpr UINT kServiceRefreshMs = 3000;
		constexpr UINT kTrayStartupRetryMs = 250;
		constexpr ULONGLONG kTrayStartupGraceMs = 8000;
		constexpr std::size_t kHistoryLimit = 1'000'000;
		constexpr wchar_t kSettingsKey[] = L"Software\\HugoLaunchTool";
		constexpr wchar_t kAutoBallSetting[] = L"AutomaticLockBall";
		constexpr wchar_t kBallPositionSetting[] = L"FloatingBallPosition";

		enum class LockPresentation { Normal, Ball, Panel };

		std::wstring UiAccessStatus() {
			const auto status = QueryUiAccess();
			if (status.error) return L"UIAccess：未知（" + std::to_wstring(status.error) + L"）";
			return status.enabled ? L"UIAccess：已启用" : L"UIAccess：未启用";
		}

		LSTATUS SaveSetting(const wchar_t* name, DWORD type, const void* data, DWORD size) {
			HKEY key = nullptr;
			const auto opened = RegCreateKeyExW(HKEY_CURRENT_USER, kSettingsKey, 0, nullptr, 0, KEY_SET_VALUE, nullptr, &key, nullptr);
			if (opened != ERROR_SUCCESS) return opened;
			const auto written = RegSetValueExW(key, name, 0, type, static_cast<const BYTE*>(data), size);
			RegCloseKey(key);
			return written;
		}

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
			IDC_LAUNCH_DETAILS, IDC_LAUNCH_STARTUP, IDC_LAUNCH_KILL,
			IDC_LAUNCH_MONITOR, IDC_LAUNCH_RESTART, IDC_LAUNCH_START, IDC_LAUNCH_DIAGNOSE_WINDOWS,
			IDC_LAUNCH_AUTO_BALL, IDC_LAUNCH_UIACCESS, IDC_LAUNCH_REQUEST_UIACCESS
		};

		bool IsServiceAction(PanelAction action) {
			return action == PanelAction::Start || action == PanelAction::Restart;
		}

		OperationMessage ExceptionMessage(const std::exception& error) {
			return { L"操作失败", WinUtils::ConvertString<std::wstring>(error.what()), true };
		}

		enum class UpdateKind { MonitorReport, ActionComplete, ServiceStatus, WindowDiagnostics, LockObservation, StartupTask };

		struct WorkerUpdate {
			UpdateKind kind;
			OperationMessage message;
			std::optional<ServiceStatusResult> status;
			std::optional<LockWindowObservation> lockObservation{};
			std::optional<StartupStatus> startupStatus{};
		};

		class Panel {
		public:
			explicit Panel(PanelInstance& instance) : instance_(instance) {}

			void CompleteHandoff() const {
				if (handoffRelease_) SetEvent(handoffRelease_.get());
			}

			int Run(HINSTANCE instance, int showCommand, PanelLaunchOptions launch) {
				const PhysicalCoordinates coordinates;
				initialShowCommand_ = showCommand == SW_HIDE ? SW_SHOWNORMAL : showCommand;
				preferLockPanel_ = launch.expandForLock;
				const HWND window = CreateDialogParamW(instance, MAKEINTRESOURCEW(IDD_LAUNCH_PANEL), nullptr,
					DialogProc, reinterpret_cast<LPARAM>(this));
				if (!window) {
					const DWORD error = GetLastError();
					const auto message = L"无法打开图形面板（Windows 错误码 " + std::to_wstring(error) + L"）";
					MessageBoxW(nullptr, message.c_str(), L"HugoLaunchTool", MB_OK | MB_ICONERROR);
					return 1;
				}

				if (launch.mode == PanelLaunchMode::Tray) {
					// Explorer may still be starting when the user logs in.
					const auto now = GetTickCount64();
					initialTrayDeadline_ = SetTimer(window, kTrayStartupTimer, kTrayStartupRetryMs, nullptr)
						? now + kTrayStartupGraceMs : now;
					RetryInitialTray();
				}
				else {
					initialDisplayPending_ = autoBallEnabled_;
					if (!initialDisplayPending_) ShowWindow(window, initialShowCommand_);
					StartLockDetection();
				}
				initialActionPending_ = launch.action != PanelAction::None;
				const DWORD publishError = instance_.Publish(window);
				if (publishError) {
					const auto message = L"无法注册 HugoLaunchTool 面板（Windows 错误码 " + std::to_wstring(publishError) + L"）";
					MessageBoxW(window, message.c_str(), L"HugoLaunchTool", MB_OK | MB_ICONERROR);
					BeginClose();
				}
				else if (initialActionPending_) {
					initialActionPending_ = PostMessageW(window, kInitialAction, static_cast<WPARAM>(launch.action), 0) != FALSE;
				}

				MSG message{};
				BOOL received = 0;
				while ((received = GetMessageW(&message, nullptr, 0, 0)) > 0) {
					if (!IsDialogMessageW(window, &message)) {
						TranslateMessage(&message);
						DispatchMessageW(&message);
					}
				}
				return publishError ? static_cast<int>(publishError) : received < 0 ? 1 : static_cast<int>(message.wParam);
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
				if (message == instance_.ActivationMessage()) {
					if (closing_) return FALSE;
					ActivatePanel();
					SetWindowLongPtrW(window_, DWLP_MSGRESULT, 1);
					return TRUE;
				}
				if (message == instance_.HandoffMessage()) {
					const auto result = AcceptHandoff(static_cast<DWORD>(wParam), lParam);
					SetWindowLongPtrW(window_, DWLP_MSGRESULT, static_cast<LONG_PTR>(result));
					return TRUE;
				}
				if (taskbarCreatedMessage_ && message == taskbarCreatedMessage_) {
					if (closing_) return TRUE;
					if (initialTrayDeadline_) RetryInitialTray();
					else if (trayRegistered_) {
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
					if (LOWORD(wParam) != WA_INACTIVE && !closing_ && !choosingAction_) RefreshStartupTask();
					return FALSE;
				case WM_DESTROY:
					instance_.Unpublish(window_);
					KillTimer(window_, kServiceTimer);
					KillTimer(window_, kLockTimer);
					KillTimer(window_, kTopmostTimer);
					KillTimer(window_, kTrayStartupTimer);
					ball_.Destroy();
					if (trayRegistered_) Shell_NotifyIconW(NIM_DELETE, &trayIcon_);
					PostQuitMessage(0);
					return TRUE;
				case WM_SIZE:
					if (wParam == SIZE_MINIMIZED && !changingPresentation_) MinimizeToTray();
					else Resize(LOWORD(lParam), HIWORD(lParam));
					return TRUE;
				case WM_DPICHANGED: {
					const auto& rect = *reinterpret_cast<const RECT*>(lParam);
					SetWindowPos(window_, nullptr, rect.left, rect.top, rect.right - rect.left, rect.bottom - rect.top,
						SWP_NOZORDER | SWP_NOACTIVATE);
					return TRUE;
				}
				case WM_EXITSIZEMOVE:
					if (lockPresentation_ == LockPresentation::Panel) panelPlacementChanged_ = true;
					return FALSE;
				case WM_SYSCOMMAND:
					if (lockPresentation_ == LockPresentation::Panel &&
						((wParam & 0xFFF0) == SC_MAXIMIZE || (wParam & 0xFFF0) == SC_RESTORE)) panelPlacementChanged_ = true;
					return FALSE;
				case WM_GETMINMAXINFO:
					if (!initialDpi_) return FALSE;
					SetMinimumSize(*reinterpret_cast<MINMAXINFO*>(lParam));
					return TRUE;
				case WM_TIMER:
					if (wParam == kTrayStartupTimer) {
						if (initialTrayDeadline_ && !closing_) RetryInitialTray();
						return TRUE;
					}
					if (wParam == kLockTimer) { RefreshLockWindow(); return TRUE; }
					if (wParam == kTopmostTimer) { MaintainLockPresentation(); return TRUE; }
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
				case kBallActivate:
					if (!closing_ && lockPresentation_ == LockPresentation::Ball) ExpandLockPanel();
					return TRUE;
				case kBallMoved:
					ballPosition_ = ball_.Position();
					if (const auto error = SaveSetting(kBallPositionSetting, REG_BINARY, &*ballPosition_, sizeof(POINT))) {
						AppendActivity({ L"悬浮球位置未能保存", L"Windows 错误码 " + std::to_wstring(error), true });
					}
					return TRUE;
				case kBallExit:
					if (lockPresentation_ != LockPresentation::Normal) BeginClose();
					return TRUE;
				case kFinishHandoff:
					if (!pendingHandoffPid_ || pendingHandoffPid_ != static_cast<DWORD>(wParam)) return TRUE;
					if (instance_.CanAcceptHandoff(std::exchange(pendingHandoffPid_, 0), lParam != 0)) BeginClose();
					else {
						choosingAction_ = false;
						RefreshControls();
					}
					return TRUE;
				case kInitialAction:
					initialActionPending_ = false;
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
				SendDlgItemMessageW(window_, IDC_LAUNCH_DETAILS, EM_SETLIMITTEXT, kHistoryLimit, 0);
				if (const auto error = RemoveLegacyLogFile()) {
					AppendActivity({ L"无法删除旧日志文件", L"Windows 错误码 " + std::to_wstring(error), true });
				}
				elevated_ = WinUtils::IsCurrentProcessAdmin();
				SetDlgItemTextW(window_, IDC_LAUNCH_UIACCESS, UiAccessStatus().c_str());
				RefreshStartupTask();
				RefreshControls();
				SetTimer(window_, kServiceTimer, kServiceRefreshMs, nullptr);
				RefreshServiceStatus();
				DWORD enabled = 1, bytes = sizeof(enabled);
				if (RegGetValueW(HKEY_CURRENT_USER, kSettingsKey, kAutoBallSetting, RRF_RT_REG_DWORD,
					nullptr, &enabled, &bytes) == ERROR_SUCCESS) autoBallEnabled_ = enabled != 0;
				POINT position{};
				bytes = sizeof(position);
				if (RegGetValueW(HKEY_CURRENT_USER, kSettingsKey, kBallPositionSetting, RRF_RT_REG_BINARY,
					nullptr, &position, &bytes) == ERROR_SUCCESS && bytes == sizeof(position)) ballPosition_ = position;
				CheckDlgButton(window_, IDC_LAUNCH_AUTO_BALL, autoBallEnabled_ ? BST_CHECKED : BST_UNCHECKED);
			}

			void StartLockDetection() {
				SetTimer(window_, kLockTimer, 500, nullptr);
				RefreshLockWindow();
			}

			void ShowInitialPanel() {
				if (std::exchange(initialDisplayPending_, false) && !closing_) ShowWindow(window_, initialShowCommand_);
			}

			void RefreshLockWindow() {
				if (closing_ || !autoBallEnabled_ || lockWorker_.joinable()) return;
				try {
					lockWorker_ = std::jthread([this] {
						LockWindowObservation observation;
						try { observation = FindLockWindow(); }
						catch (const std::exception&) { observation.error = ERROR_UNHANDLED_EXCEPTION; }
						Publish({ UpdateKind::LockObservation, {}, std::nullopt, observation });
					});
				}
				catch (const std::exception& error) { AppendActivity(ExceptionMessage(error)); ShowInitialPanel(); }
			}

			void ApplyLockObservation(const LockWindowObservation& observation) {
				if (closing_ || !autoBallEnabled_) return;
				if (observation.error) {
					if (lastLockError_ != observation.error) AppendActivity({ L"自动锁屏检测暂时失败",
						L"Windows 错误码 " + std::to_wstring(observation.error), true });
					lastLockError_ = observation.error;
					missingLockSince_ = 0;
					ShowInitialPanel();
					return;
				}
				lastLockError_ = ERROR_SUCCESS;
				if (choosingAction_) return;
				if (observation.target) {
					missingLockSince_ = 0;
					const bool changedMonitor = !lockTarget_ || !EqualRect(&lockTarget_->monitorRect, &observation.target->monitorRect);
					lockTarget_ = observation.target;
					if (lockPresentation_ == LockPresentation::Normal) EnterLockMode();
					else if (changedMonitor && lockPresentation_ == LockPresentation::Ball) ShowFloatingBall();
				}
				else {
					ShowInitialPanel();
					if (lockPresentation_ != LockPresentation::Normal) {
						if (!missingLockSince_) missingLockSince_ = GetTickCount64();
						else if (GetTickCount64() - missingLockSince_ >= 1000) LeaveLockMode();
					}
				}
				preferLockPanel_ = false;
			}

			void EnterLockMode() {
				normalPlacement_.length = sizeof(normalPlacement_);
				GetWindowPlacement(window_, &normalPlacement_);
				normalWasTray_ = hiddenToTray_;
				normalWasVisible_ = initialDisplayPending_ || IsWindowVisible(window_);
				normalWasTopmost_ = (GetWindowLongPtrW(window_, GWL_EXSTYLE) & WS_EX_TOPMOST) != 0;
				if (initialDisplayPending_) normalPlacement_.showCmd = initialShowCommand_;
				initialDisplayPending_ = false;
				panelPlacementChanged_ = false;
				hiddenToTray_ = false;
				lockPresentation_ = LockPresentation::Ball;
				SetTimer(window_, kTopmostTimer, 100, nullptr);
				AppendActivity({ L"检测到希沃锁屏，已启用悬浮球模式", {}, false });
				if (preferLockPanel_) ExpandLockPanel();
				else ShowFloatingBall();
			}

			void ShowFloatingBall() {
				if (closing_ || !lockTarget_) return;
				lockPresentation_ = LockPresentation::Ball;
				if (!ball_.Show(window_, kBallActivate, kBallMoved, kBallExit, lockTarget_->monitorRect, ballPosition_)) {
					AppendActivity({ L"无法显示悬浮球，已打开操作面板", L"Windows 错误码 " + std::to_wstring(GetLastError()), true });
					ExpandLockPanel();
					return;
				}
				ShowWindow(window_, SW_HIDE);
			}

			void ExpandLockPanel() {
				if (closing_ || !lockTarget_) return;
				ball_.Hide();
				lockPresentation_ = LockPresentation::Panel;
				changingPresentation_ = true;
				ShowWindow(window_, IsIconic(window_) ? SW_RESTORE : SW_SHOW);
				if (!panelPlacementChanged_) {
					RECT rect{};
					GetWindowRect(window_, &rect);
					const auto& screen = lockTarget_->monitorRect;
					const int width = (std::min)(rect.right - rect.left, screen.right - screen.left);
					const int height = (std::min)(rect.bottom - rect.top, screen.bottom - screen.top);
					SetWindowPos(window_, HWND_TOPMOST, screen.left + (screen.right - screen.left - width) / 2,
						screen.top + (screen.bottom - screen.top - height) / 2, width, height, SWP_NOACTIVATE);
				}
				changingPresentation_ = false;
				MaintainLockPresentation();
				SetForegroundWindow(window_);
			}

			void MaintainLockPresentation() {
				if (closing_ || choosingAction_) return;
				if (lockPresentation_ == LockPresentation::Ball) ball_.KeepOnTop();
				else if (lockPresentation_ == LockPresentation::Panel && IsWindowVisible(window_)) {
					SetWindowPos(window_, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
				}
			}

			void LeaveLockMode() {
				if (lockPresentation_ == LockPresentation::Normal) return;
				ball_.Hide();
				KillTimer(window_, kTopmostTimer);
				if (panelPlacementChanged_) GetWindowPlacement(window_, &normalPlacement_);
				lockPresentation_ = LockPresentation::Normal;
				lockTarget_.reset();
				missingLockSince_ = 0;
				changingPresentation_ = true;
				SetWindowPos(window_, normalWasTopmost_ ? HWND_TOPMOST : HWND_NOTOPMOST,
					0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
				hiddenToTray_ = normalWasTray_;
				if (normalWasTray_ || !normalWasVisible_) normalPlacement_.showCmd = SW_HIDE;
				SetWindowPlacement(window_, &normalPlacement_);
				if (normalWasTray_ || !normalWasVisible_) ShowWindow(window_, SW_HIDE);
				changingPresentation_ = false;
				if (normalWasTray_ && !EnsureTrayIcon()) ShowTrayFailure();
				AppendActivity({ L"希沃锁屏已消失，已恢复普通模式", {}, false });
			}

			void ToggleAutomaticBall() {
				if (closing_) return;
				const DWORD enabled = IsDlgButtonChecked(window_, IDC_LAUNCH_AUTO_BALL) == BST_CHECKED;
				if (const auto error = SaveSetting(kAutoBallSetting, REG_DWORD, &enabled, sizeof(enabled))) {
					CheckDlgButton(window_, IDC_LAUNCH_AUTO_BALL, autoBallEnabled_ ? BST_CHECKED : BST_UNCHECKED);
					AppendActivity({ L"无法保存自动悬浮球设置", L"Windows 错误码 " + std::to_wstring(error), true });
					return;
				}
				autoBallEnabled_ = enabled != 0;
				if (autoBallEnabled_) RefreshLockWindow();
				else { LeaveLockMode(); ShowInitialPanel(); }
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

			void RetryInitialTray() {
				if (EnsureTrayIcon()) hiddenToTray_ = true;
				else if (GetTickCount64() < initialTrayDeadline_) return;

				initialTrayDeadline_ = 0;
				KillTimer(window_, kTrayStartupTimer);
				if (!hiddenToTray_) ShowTrayFailure();
				StartLockDetection();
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
				if (lockPresentation_ != LockPresentation::Normal) { ShowFloatingBall(); return; }
				if (!EnsureTrayIcon()) {
					ShowTrayFailure();
					return;
				}
				hiddenToTray_ = true;
				ShowWindow(window_, SW_HIDE);
			}

			void RestorePanel() {
				if (lockPresentation_ != LockPresentation::Normal) { ExpandLockPanel(); return; }
				hiddenToTray_ = false;
				ShowWindow(window_, IsIconic(window_) ? SW_RESTORE : SW_SHOW);
				SetForegroundWindow(window_);
			}

			void ActivatePanel() {
				if (initialDisplayPending_ || initialTrayDeadline_) preferLockPanel_ = true;
				initialDisplayPending_ = false;
				if (initialTrayDeadline_) {
					initialTrayDeadline_ = 0;
					KillTimer(window_, kTrayStartupTimer);
					StartLockDetection();
				}
				RestorePanel();
			}

			DWORD_PTR AcceptHandoff(DWORD pid, LPARAM requestedAction) {
				if (closing_ || choosingAction_ || initialActionPending_ || changingStartup_ || requestedAction < 0 ||
					requestedAction > static_cast<LPARAM>(PanelAction::Start)) return 0;
				const auto action = static_cast<PanelAction>(requestedAction);
				const bool silent = action == PanelAction::None;
				if (silent && elevated_ && QueryUiAccess().enabled) return 0;
				if (!instance_.CanAcceptHandoff(pid, silent)) return 0;

				if (active_ != PanelAction::None && (!silent || active_ != PanelAction::Monitor || stoppingMonitor_)) return 0;

				const bool inLock = lockPresentation_ != LockPresentation::Normal;
				DWORD_PTR state = PanelHandoffAccepted;
				if (inLock ? normalWasTray_ : (hiddenToTray_ || initialTrayDeadline_)) state |= PanelHandoffFromTray;
				if (lockPresentation_ == LockPresentation::Panel) state |= PanelHandoffLockExpanded;
				if (active_ == PanelAction::Monitor) state |= PanelHandoffResumeMonitor;
				if (!PostMessageW(window_, kFinishHandoff, pid, silent)) return 0;
				pendingHandoffPid_ = pid;
				choosingAction_ = true;
				return state;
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
					else if (id == IDC_LAUNCH_UIACCESS || id == IDC_LAUNCH_REQUEST_UIACCESS) {
						x += dx;
						y += dy;
					}
					else if (id == IDC_LAUNCH_STARTUP || id == IDC_LAUNCH_DIAGNOSE_WINDOWS || id == IDC_LAUNCH_AUTO_BALL) {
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
				if (command == IDC_LAUNCH_REQUEST_UIACCESS) { EnableUiAccess(); return true; }
				if (command == IDC_LAUNCH_AUTO_BALL) { ToggleAutomaticBall(); return true; }
				if (command == IDCANCEL) {
					ConfirmClose();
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
					auto elevation = RequestElevatedPanel(window_, button->argument);
					choosingAction_ = false;
					if (!elevation.error) {
						handoffRelease_ = std::move(elevation.release);
						BeginClose();
						return;
					}
					AppendActivity({ elevation.error == ERROR_CANCELLED ? L"已取消管理员授权" : L"管理员授权失败",
						FormatOperationError({ OperationStage::RequestElevation, elevation.error }), true });
					RefreshControls();
					return;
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
							message = { L"窗口检测诊断完成", FormatWindowDiagnostics(scan),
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
					case UpdateKind::LockObservation:
						lockWorker_.join();
						if (update.lockObservation) ApplyLockObservation(*update.lockObservation);
						break;
					case UpdateKind::StartupTask:
						startupWorker_.join();
						changingStartup_ = false;
						startupStatus_ = update.startupStatus.value_or(StartupStatus{
							StartupState::Missing, OperationError{ OperationStage::ReadStartupRegistration, ERROR_UNHANDLED_EXCEPTION } });
						RefreshStartupButton();
						AppendActivity(update.message);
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
				RefreshStartupButton();
				EnableWindow(GetDlgItem(window_, IDC_LAUNCH_DIAGNOSE_WINDOWS), !closing_ && !diagnosticWorker_.joinable());
				EnableWindow(GetDlgItem(window_, IDC_LAUNCH_AUTO_BALL), !closing_);
				EnableWindow(GetDlgItem(window_, IDC_LAUNCH_REQUEST_UIACCESS), canSelect &&
					(active_ == PanelAction::None || active_ == PanelAction::Monitor) && !QueryUiAccess().enabled);
				RefreshTrayTooltip();
			}

			void AppendActivity(const OperationMessage& result) {
				if (result.summary.empty()) return;
				SetDlgItemTextW(window_, IDC_LAUNCH_SUMMARY, result.summary.c_str());
				std::wstring entry = result.summary;
				if (!result.details.empty()) entry += L"\r\n" + result.details;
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

			void RefreshStartupButton() const {
				const wchar_t* label = L"创建登录任务";
				if (startupStatus_.error) label = L"检查登录任务";
				else if (startupStatus_.legacyRun) label = L"迁移旧自启动";
				else if (startupStatus_.state == StartupState::Disabled) label = L"启用登录任务";
				else if (startupStatus_.state == StartupState::Enabled) label = L"关闭登录任务";
				else if (startupStatus_.state == StartupState::Outdated) label = L"修复登录任务";
				SetDlgItemTextW(window_, IDC_LAUNCH_STARTUP, label);
				EnableWindow(GetDlgItem(window_, IDC_LAUNCH_STARTUP), !closing_ && !startupWorker_.joinable());
			}

			void RefreshStartupTask(std::optional<StartupChange> change = std::nullopt, bool report = false) {
				if (closing_ || startupWorker_.joinable()) return;
				try {
					changingStartup_ = change.has_value();
					startupWorker_ = std::jthread([this, change, report, previous = startupStatus_] {
						try {
							auto status = QueryStartupTask();
							OperationMessage message;
							if (status.error && (change || report)) {
								message = { L"无法读取登录任务", FormatOperationError(*status.error), true };
							}
							else if (change && (status.state != previous.state || status.legacyRun != previous.legacyRun)) {
								message = { L"登录任务状态已变化", L"请查看按钮上的最新状态后再试。", true };
							}
							else if (change) {
								const auto error = RequestStartupChange(*change, window_);
								status = QueryStartupTask();
								if (error || status.error) {
									message = { L"无法确认登录任务设置", FormatOperationError(error ? *error : *status.error), true };
								}
								else if (!status.legacyRun && (*change == StartupChange::Enable ? status.state == StartupState::Enabled
									: (status.state == StartupState::Disabled || status.state == StartupState::Missing))) {
									message = *change == StartupChange::Enable
										? OperationMessage{ L"登录任务已开启", L"当前账户登录后将启动安装版并静默进入托盘。", false }
										: OperationMessage{ L"登录任务已关闭", {}, false };
								}
								else message = { L"登录任务设置未生效", L"请检查当前配置后重试。", true };
							}
							Publish({ UpdateKind::StartupTask, std::move(message), std::nullopt, std::nullopt, status });
						}
						catch (const std::exception& error) {
							Publish({ UpdateKind::StartupTask, ExceptionMessage(error), std::nullopt });
						}
					});
				}
				catch (const std::exception& error) {
					changingStartup_ = false;
					startupStatus_.error = OperationError{ OperationStage::ReadStartupRegistration, ERROR_NOT_ENOUGH_MEMORY };
					AppendActivity(ExceptionMessage(error));
				}
				RefreshStartupButton();
			}

			void ToggleStartupRegistration() {
				if (closing_ || choosingAction_ || startupWorker_.joinable()) return;
				if (startupStatus_.error) {
					RefreshStartupTask(std::nullopt, true);
					return;
				}
				auto change = startupStatus_.state == StartupState::Enabled ? StartupChange::Disable : StartupChange::Enable;
				if (startupStatus_.legacyRun || startupStatus_.state == StartupState::Outdated) {
					choosingAction_ = true;
					const int choice = MessageBoxW(window_,
						startupStatus_.legacyRun
							? L"检测到旧版自启动。选择「是」迁移并启用登录任务，选择「否」关闭本程序的登录自启动。"
							: L"登录任务配置已过期。选择「是」修复并启用，选择「否」关闭任务。",
						L"HugoLaunchTool", MB_YESNOCANCEL | MB_ICONQUESTION | MB_DEFBUTTON3);
					choosingAction_ = false;
					if (choice != IDYES && choice != IDNO) return;
					change = choice == IDYES ? StartupChange::Enable : StartupChange::Disable;
				}
				RefreshStartupTask(change);
			}

			void EnableUiAccess() {
				if (closing_ || choosingAction_ || stoppingMonitor_ ||
					(active_ != PanelAction::None && active_ != PanelAction::Monitor)) return;
				choosingAction_ = true;
				RefreshControls();
				const std::wstring argument = active_ == PanelAction::Monitor ? L"--gui-monitor"
					: lockPresentation_ != LockPresentation::Normal ? L"--gui-uiaccess" : L"--gui";
				auto result = RequestInstalledUiAccess(window_, argument);
				choosingAction_ = false;
				if (result.status == UiAccessLaunchStatus::Relaunched) {
					handoffRelease_ = std::move(result.release);
					BeginClose();
					return;
				}
				SetDlgItemTextW(window_, IDC_LAUNCH_UIACCESS, UiAccessStatus().c_str());
				AppendActivity({ result.status == UiAccessLaunchStatus::AlreadyEnabled ? L"UIAccess 已启用" : L"UIAccess 获取未完成",
					result.details + (result.error ? L"\r\nWindows 错误码 " + std::to_wstring(result.error) : L""), result.error != 0 });
				RefreshControls();
			}

			void ConfirmClose() {
				if (closing_ || choosingAction_) return;
				if (lockPresentation_ != LockPresentation::Normal) { BeginClose(); return; }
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
				KillTimer(window_, kLockTimer);
				KillTimer(window_, kTopmostTimer);
				KillTimer(window_, kTrayStartupTimer);
				ball_.Hide();
				queued_ = PanelAction::None;
				if (active_ == PanelAction::Monitor) StopMonitor();
				else RefreshControls();
				if (actionWorker_.joinable() || statusWorker_.joinable() || diagnosticWorker_.joinable() || lockWorker_.joinable() ||
					startupWorker_.joinable()) {
					SetDlgItemTextW(window_, IDC_LAUNCH_SUMMARY, L"正在等待当前操作完成后退出…");
				}
				TryClose();
			}

			void TryClose() const {
				if (closing_ && !actionWorker_.joinable() && !statusWorker_.joinable() && !diagnosticWorker_.joinable() &&
					!lockWorker_.joinable() && !startupWorker_.joinable()) DestroyWindow(window_);
			}

			PanelInstance& instance_;
			HandoffEvent handoffRelease_{ nullptr, CloseHandle };
			HWND window_ = nullptr;
			NOTIFYICONDATAW trayIcon_{};
			UINT taskbarCreatedMessage_ = 0;
			UINT initialDpi_ = 0;
			RECT initialClient_{};
			RECT initialWindow_{};
			std::array<RECT, kLayoutControls.size()> initialControls_{};
			bool elevated_ = false;
			bool initialActionPending_ = false;
			DWORD pendingHandoffPid_ = 0;
			bool trayRegistered_ = false;
			bool trayVersion4_ = false;
			bool hiddenToTray_ = false;
			bool closing_ = false;
			bool stoppingMonitor_ = false;
			bool monitorFailed_ = false;
			bool choosingAction_ = false;
			bool discardPendingStatus_ = false;
			bool changingStartup_ = false;
			PanelAction active_ = PanelAction::None;
			PanelAction queued_ = PanelAction::None;
			std::wstring history_;
			std::mutex updatesMutex_;
			std::vector<WorkerUpdate> updates_;
			std::optional<OperationLock> actionLock_;
			std::jthread actionWorker_;
			std::jthread statusWorker_;
			std::jthread diagnosticWorker_;
			std::jthread lockWorker_;
			std::jthread startupWorker_;
			StartupStatus startupStatus_;
			FloatingBall ball_;
			LockPresentation lockPresentation_ = LockPresentation::Normal;
			std::optional<LockWindowTarget> lockTarget_;
			std::optional<POINT> ballPosition_;
			WINDOWPLACEMENT normalPlacement_{};
			bool autoBallEnabled_ = true, initialDisplayPending_ = false, preferLockPanel_ = false;
			bool normalWasTray_ = false, normalWasVisible_ = true, normalWasTopmost_ = false;
			bool changingPresentation_ = false, panelPlacementChanged_ = false;
			int initialShowCommand_ = SW_SHOWNORMAL;
			ULONGLONG initialTrayDeadline_ = 0;
			ULONGLONG missingLockSince_ = 0;
			DWORD lastLockError_ = ERROR_SUCCESS;
		};
	}

	std::optional<PanelLaunchOptions> ParsePanelCommand(std::wstring_view arguments) {
		constexpr std::wstring_view whitespace = L" \t\r\n";
		const auto first = arguments.find_first_not_of(whitespace);
		if (first == std::wstring_view::npos) return PanelLaunchOptions{};
		arguments = arguments.substr(first, arguments.find_last_not_of(whitespace) - first + 1);
		if (arguments.size() >= 2 && arguments.front() == L'"' && arguments.back() == L'"') {
			arguments.remove_prefix(1);
			arguments.remove_suffix(1);
		}
		if (arguments == L"--gui") return PanelLaunchOptions{};
		if (arguments == L"--gui-uiaccess") return PanelLaunchOptions{ PanelAction::None, PanelLaunchMode::Normal, true };
		if (arguments == L"--gui-tray") return PanelLaunchOptions{ PanelAction::None, PanelLaunchMode::Tray };
		const auto button = std::ranges::find_if(kButtons,
			[arguments](const ActionButton& entry) { return arguments == entry.argument; });
		if (button != kButtons.end()) return PanelLaunchOptions{ button->action, PanelLaunchMode::Normal, true };
		return std::nullopt;
	}

	int RunLaunchPanel(HINSTANCE instance, int showCommand, PanelLaunchOptions launch, const PanelHandoff& handoff) {
		PanelInstance ownership;
		const DWORD error = ownership.Acquire(launch, handoff);
		if (error == ERROR_ALREADY_EXISTS) return 0;
		if (error) {
			if (!handoff.previousPid) {
				const auto message = L"无法打开 HugoLaunchTool 面板（Windows 错误码 " + std::to_wstring(error) + L"）";
				MessageBoxW(nullptr, message.c_str(), L"HugoLaunchTool", MB_OK | MB_ICONERROR);
			}
			return static_cast<int>(error);
		}
		Panel panel(ownership);
		const int result = panel.Run(instance, showCommand, launch);
		ownership.Release();
		panel.CompleteHandoff();
		return result;
	}

}
