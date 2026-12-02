#include <windows.h>
#include <shellapi.h>
#include "FloatingBall.h"
#include "resource.h"

#include <algorithm>
#include <filesystem>
#include <iostream>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace {
	int checks = 0;
	bool requireUiAccess = false;
	void Check(bool passed, const char* message) {
		++checks;
		if (!passed) throw std::runtime_error(message);
	}
	void Pump() {
		MSG message{};
		while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) {
			TranslateMessage(&message); DispatchMessageW(&message);
		}
	}
	template<class Predicate> void Wait(Predicate predicate, const char* message) {
		const auto deadline = GetTickCount64() + 15000;
		while (GetTickCount64() < deadline) {
			Pump();
			if (predicate()) { Check(true, message); return; }
			Sleep(25);
		}
		Check(false, message);
	}
	bool Visible(HWND window) { return window && IsWindow(window) && IsWindowVisible(window); }

	struct PanelShowObserver {
		static inline std::vector<DWORD> shownProcesses;
		HWINEVENTHOOK hook = nullptr;

		static void CALLBACK OnShow(HWINEVENTHOOK, DWORD, HWND window, LONG object, LONG child, DWORD, DWORD) {
			if (!window || object != OBJID_WINDOW || child != CHILDID_SELF) return;
			wchar_t name[16]{};
			if (!GetClassNameW(window, name, 16) || wcscmp(name, L"#32770") != 0) return;
			DWORD pid = 0;
			GetWindowThreadProcessId(window, &pid);
			shownProcesses.push_back(pid);
		}

		PanelShowObserver() {
			shownProcesses.clear();
			hook = SetWinEventHook(EVENT_OBJECT_SHOW, EVENT_OBJECT_SHOW, nullptr, OnShow, 0, 0,
				WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS);
			Check(hook != nullptr, "observe panel show events from before process launch");
		}
		~PanelShowObserver() { UnhookWinEvent(hook); }

		bool WasShown(DWORD pid) const {
			Pump();
			return std::ranges::find(shownProcesses, pid) != shownProcesses.end();
		}
	};

	void Send(HWND window, UINT message, WPARAM wParam = 0, LPARAM lParam = 0) {
		DWORD_PTR result = 0;
		Check(SendMessageTimeoutW(window, message, wParam, lParam, SMTO_ABORTIFHUNG | SMTO_BLOCK,
			5000, &result) != 0, "GUI message completed without a hang");
	}
	std::wstring Text(HWND window) {
		wchar_t buffer[512]{};
		DWORD_PTR result = 0;
		if (!SendMessageTimeoutW(window, WM_GETTEXT, 512, reinterpret_cast<LPARAM>(buffer),
			SMTO_ABORTIFHUNG | SMTO_BLOCK, 2000, &result)) return {};
		return buffer;
	}
	struct WindowQuery {
		DWORD pid = 0;
		const wchar_t* name = nullptr;
		HWND owner = nullptr, found = nullptr;
	};
	BOOL CALLBACK FindCallback(HWND window, LPARAM parameter) {
		auto& query = *reinterpret_cast<WindowQuery*>(parameter);
		DWORD pid = 0;
		GetWindowThreadProcessId(window, &pid);
		if (query.pid && query.pid != pid) return TRUE;
		if (query.owner && GetWindow(window, GW_OWNER) != query.owner) return TRUE;
		wchar_t name[256]{};
		GetClassNameW(window, name, 256);
		if (std::wstring(name) != query.name) return TRUE;
		query.found = window;
		return FALSE;
	}
	HWND Find(DWORD pid, const wchar_t* className) {
		WindowQuery query{ pid, className };
		EnumWindows(FindCallback, reinterpret_cast<LPARAM>(&query));
		return query.found;
	}
	HWND OwnedDialog(HWND owner) {
		WindowQuery query{ 0, L"#32770", owner };
		EnumWindows(FindCallback, reinterpret_cast<LPARAM>(&query));
		return query.found;
	}
	struct InstalledQuery {
		std::wstring path;
		HWND window = nullptr;
		bool countAll = false;
		unsigned panels = 0;
	};
	BOOL CALLBACK FindInstalledCallback(HWND window, LPARAM parameter) {
		auto& query = *reinterpret_cast<InstalledQuery*>(parameter);
		wchar_t klass[64]{};
		GetClassNameW(window, klass, 64);
		if (std::wstring(klass) != L"#32770") return TRUE;
		DWORD pid = 0;
		GetWindowThreadProcessId(window, &pid);
		const HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
		if (!process) return TRUE;
		wchar_t path[32768]{}; DWORD size = 32768;
		const BOOL read = QueryFullProcessImageNameW(process, 0, path, &size);
		CloseHandle(process);
		if (read && _wcsicmp(path, query.path.c_str()) == 0) {
			query.window = window;
			++query.panels;
			return query.countAll ? TRUE : FALSE;
		}
		return TRUE;
	}

	struct SettingsGuard {
		static constexpr wchar_t keyName[] = L"Software\\HugoLaunchTool";
		HKEY key = nullptr;
		std::optional<DWORD> previousEnabled;
		std::optional<POINT> previousPosition;
		SettingsGuard() {
			Check(RegCreateKeyExW(HKEY_CURRENT_USER, keyName, 0, nullptr, 0, KEY_QUERY_VALUE | KEY_SET_VALUE,
				nullptr, &key, nullptr) == ERROR_SUCCESS, "open test settings");
			DWORD value = 0, bytes = sizeof(value);
			if (RegGetValueW(key, nullptr, L"AutomaticLockBall", RRF_RT_REG_DWORD, nullptr, &value, &bytes) == ERROR_SUCCESS) previousEnabled = value;
			POINT position{};
			bytes = sizeof(position);
			if (RegGetValueW(key, nullptr, L"FloatingBallPosition", RRF_RT_REG_BINARY, nullptr, &position, &bytes) == ERROR_SUCCESS && bytes == sizeof(position)) previousPosition = position;
			SetBallEnabled(1);
			RegDeleteValueW(key, L"FloatingBallPosition");
		}
		void SetBallEnabled(DWORD value) const {
			Check(RegSetValueExW(key, L"AutomaticLockBall", 0, REG_DWORD,
				reinterpret_cast<const BYTE*>(&value), sizeof(value)) == ERROR_SUCCESS, "set automatic ball option for tests");
		}
		~SettingsGuard() {
			if (!key) return;
			if (previousEnabled) RegSetValueExW(key, L"AutomaticLockBall", 0, REG_DWORD,
				reinterpret_cast<const BYTE*>(&*previousEnabled), sizeof(DWORD));
			else RegDeleteValueW(key, L"AutomaticLockBall");
			if (previousPosition) RegSetValueExW(key, L"FloatingBallPosition", 0, REG_BINARY,
				reinterpret_cast<const BYTE*>(&*previousPosition), sizeof(POINT));
			else RegDeleteValueW(key, L"FloatingBallPosition");
			RegCloseKey(key);
		}
	};

	HANDLE StartApp(const wchar_t* executable, const wchar_t* arguments, const wchar_t* verb = nullptr) {
		SHELLEXECUTEINFOW startup{};
		startup.cbSize = sizeof(startup); startup.fMask = SEE_MASK_NOCLOSEPROCESS | SEE_MASK_NOASYNC;
		startup.lpVerb = verb;
		startup.lpFile = executable;
		startup.lpParameters = std::filesystem::path(executable).extension() == L".lnk" ? nullptr : arguments;
		startup.nShow = SW_SHOWNORMAL;
		Check(ShellExecuteExW(&startup) != FALSE && startup.hProcess, "start actual application through Windows shell");
		return startup.hProcess;
	}

	void OpenTrayPanel(HWND panel) {
		// Simulate the shell's double-click callback in both tray notification formats.
		Send(panel, WM_APP + 3, 1, MAKELPARAM(WM_LBUTTONDBLCLK, 1));
		Wait([&] { return Visible(panel); }, "tray double-click restores the panel");
	}

	void ClickLockBall(HWND ball) {
		Check(Visible(ball), "ball is visible before click");
		Send(ball, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(20, 20));
		Send(ball, WM_LBUTTONUP, 0, MAKELPARAM(20, 20));
	}

	struct App {
		PROCESS_INFORMATION process{};
		HWND panel = nullptr;
		explicit App(const wchar_t* executable, const wchar_t* arguments = L"--gui", const wchar_t* verb = nullptr) {
			process.hProcess = StartApp(executable, arguments, verb);
			process.dwProcessId = GetProcessId(process.hProcess);
			Wait([&] { panel = Find(process.dwProcessId, L"#32770"); return panel != nullptr; }, "main panel was created");
			HANDLE token = nullptr;
			Check(OpenProcessToken(process.hProcess, TOKEN_QUERY, &token) != FALSE, "query actual application token");
			DWORD enabled = 0, bytes = 0;
			const BOOL queried = GetTokenInformation(token, TokenUIAccess, &enabled, sizeof(enabled), &bytes);
			CloseHandle(token);
			Check(queried != FALSE, "read actual UIAccess flag");
			if (requireUiAccess) Check(enabled != 0, "Windows granted UIAccess to the signed installed application");
			Wait([&] { return Text(GetDlgItem(panel, IDC_LAUNCH_UIACCESS)) ==
				(enabled ? L"UIAccess：已启用" : L"UIAccess：未启用"); }, "UIAccess label matches the real process token");
		}
		~App() {
			if (!process.hProcess) return;
			if (IsWindow(panel)) PostMessageW(panel, WM_CLOSE, 0, 0);
			if (WaitForSingleObject(process.hProcess, 5000) == WAIT_TIMEOUT) {
				TerminateProcess(process.hProcess, 99); WaitForSingleObject(process.hProcess, 5000);
			}
			if (process.hThread) CloseHandle(process.hThread);
			CloseHandle(process.hProcess);
		}
		HWND Ball() const { return Find(process.dwProcessId, HugoLaunchTool::kFloatingBallClass); }
		void Exited() {
			Wait([&] { return WaitForSingleObject(process.hProcess, 0) == WAIT_OBJECT_0; }, "application fully exited");
			DWORD code = 1;
			GetExitCodeProcess(process.hProcess, &code);
			Check(code == 0 && !IsWindow(panel) && !Ball(), "clean exit removed panel and floating ball");
		}
		void OpenFromTray() const {
			OpenTrayPanel(panel);
		}
		void OpenBall() {
			ClickLockBall(Ball());
			Wait([&] { return Visible(panel) && !Visible(Ball()); }, "ball click opens panel");
			Wait([&] { return (GetWindowLongPtrW(panel, GWL_EXSTYLE) & WS_EX_TOPMOST) != 0; }, "expanded lock panel is topmost");
		}
		void DragBall() {
			RECT before{};
			const HWND ball = Ball();
			GetWindowRect(ball, &before);
			Send(ball, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(20, 20));
			Send(ball, WM_MOUSEMOVE, MK_LBUTTON, MAKELPARAM(-44, -4));
			Send(ball, WM_LBUTTONUP, 0, MAKELPARAM(20, 20));
			RECT after{};
			GetWindowRect(ball, &after);
			Check(before.left != after.left || before.top != after.top, "drag moved floating ball");
			Check(Visible(ball) && !Visible(panel), "drag did not expand panel");
			Wait([&] {
				POINT saved{}; DWORD bytes = sizeof(saved);
				return RegGetValueW(HKEY_CURRENT_USER, SettingsGuard::keyName, L"FloatingBallPosition",
					RRF_RT_REG_BINARY, nullptr, &saved, &bytes) == ERROR_SUCCESS && saved.x == after.left && saved.y == after.top;
			}, "dragged position was saved");
		}
	};

	struct Lock {
		HWND window = nullptr;
		Lock() {
			WNDCLASSW klass{};
			klass.lpfnWndProc = DefWindowProcW;
			klass.hInstance = GetModuleHandleW(nullptr);
			klass.lpszClassName = L"HugoLaunchTool.UiTestLock";
			RegisterClassW(&klass);
			MONITORINFO info{}; info.cbSize = sizeof(info);
			Check(GetMonitorInfoW(MonitorFromPoint({ 0, 0 }, MONITOR_DEFAULTTOPRIMARY), &info) != FALSE, "find fixture monitor");
			const auto& r = info.rcMonitor;
			window = CreateWindowExW(WS_EX_TOPMOST, klass.lpszClassName, L"希沃管家", WS_POPUP,
				r.left, r.top, r.right - r.left, r.bottom - r.top, nullptr, nullptr, klass.hInstance, nullptr);
			Check(window != nullptr, "create simulated lock window");
		}
		~Lock() { if (window) DestroyWindow(window); }
		void Show() { ShowWindow(window, SW_SHOWNOACTIVATE); }
		void Hide() { ShowWindow(window, SW_HIDE); }
	};

	void VisibleSession(const wchar_t* executable) {
		App app(executable);
		Wait([&] { return Visible(app.panel); }, "normal startup displays existing panel");
		Check(GetDlgItem(app.panel, 1010) == nullptr, "old Open Log button is removed");
		if (requireUiAccess) Check(!IsWindowEnabled(GetDlgItem(app.panel, IDC_LAUNCH_REQUEST_UIACCESS)), "already enabled UIAccess cannot trigger a relaunch loop");
		else {
			Send(GetDlgItem(app.panel, IDC_LAUNCH_REQUEST_UIACCESS), BM_CLICK);
			Check(Visible(app.panel), "missing UIAccess deployment keeps original panel running");
			Check(Text(GetDlgItem(app.panel, IDC_LAUNCH_SUMMARY)) == L"UIAccess 获取未完成", "missing deployment has a visible failure result");
		}
		Send(GetDlgItem(app.panel, IDC_LAUNCH_DIAGNOSE_WINDOWS), BM_CLICK);
		Wait([&] { return Text(GetDlgItem(app.panel, IDC_LAUNCH_SUMMARY)) == L"窗口检测诊断完成"; }, "diagnostic status remains visible in panel");
		Check(Text(GetDlgItem(app.panel, IDC_LAUNCH_DETAILS)).find(L"窗口检测诊断：") != std::wstring::npos, "diagnostic details are displayed without a log file");
		Check(!Visible(app.Ball()), "no floating ball without lock");
		if (Text(GetDlgItem(app.panel, IDC_LAUNCH_PERMISSION)) == L"权限：管理员") {
			Send(GetDlgItem(app.panel, IDC_LAUNCH_MONITOR), BM_CLICK);
			Wait([&] { return Text(GetDlgItem(app.panel, IDC_LAUNCH_MONITOR_STATUS)).find(L"运行中") != std::wstring::npos; }, "normal-mode monitor starts");
			PostMessageW(app.panel, WM_CLOSE, 0, 0);
			Wait([&] { return OwnedDialog(app.panel) != nullptr; }, "normal close retains monitor confirmation dialog");
			Send(OwnedDialog(app.panel), WM_COMMAND, MAKEWPARAM(IDCANCEL, BN_CLICKED));
			Wait([&] { return OwnedDialog(app.panel) == nullptr; }, "normal close confirmation can be cancelled");
			Send(GetDlgItem(app.panel, IDC_LAUNCH_MONITOR), BM_CLICK);
			Wait([&] { return Text(GetDlgItem(app.panel, IDC_LAUNCH_MONITOR_STATUS)).find(L"已停止") != std::wstring::npos; }, "normal monitor can still stop");
		}
		Lock lock; lock.Show();
		Wait([&] { return Visible(app.Ball()) && !Visible(app.panel); }, "lock appearance switches to ball");
		RECT rect{};
		GetWindowRect(app.Ball(), &rect);
		Check(rect.right - rect.left == MulDiv(48, static_cast<int>(GetDpiForWindow(app.Ball())), 96), "ball uses 48 DIP size");
		app.DragBall();
		app.OpenBall();
		PostMessageW(app.panel, WM_SYSCOMMAND, SC_MINIMIZE, 0);
		Wait([&] { return Visible(app.Ball()) && !Visible(app.panel); }, "lock minimize returns to ball");
		app.OpenBall();
		lock.Hide();
		Wait([&] { return Visible(app.panel) && !Visible(app.Ball()) &&
			!(GetWindowLongPtrW(app.panel, GWL_EXSTYLE) & WS_EX_TOPMOST); }, "lock disappearance restores ordinary visible panel");
		lock.Show();
		Wait([&] { return Visible(app.Ball()) && !Visible(app.panel); }, "next lock appearance starts with ball again");
		app.OpenBall();
		if (Text(GetDlgItem(app.panel, IDC_LAUNCH_PERMISSION)) == L"权限：管理员") {
			Send(GetDlgItem(app.panel, IDC_LAUNCH_MONITOR), BM_CLICK);
			Wait([&] { return Text(GetDlgItem(app.panel, IDC_LAUNCH_MONITOR_STATUS)).find(L"运行中") != std::wstring::npos; }, "start monitor before closing lock panel");
		}
		PostMessageW(app.panel, WM_CLOSE, 0, 0);
		app.Exited();
	}
	void TraySession(const wchar_t* executable) {
		App app(executable);
		Wait([&] { return Visible(app.panel); }, "normal panel ready for minimize");
		PostMessageW(app.panel, WM_SYSCOMMAND, SC_MINIMIZE, 0);
		Wait([&] { return !Visible(app.panel); }, "normal minimize keeps tray behavior");
		Check(!Visible(app.Ball()), "normal minimize does not show ball");
		Lock lock; lock.Show();
		Wait([&] { return Visible(app.Ball()); }, "lock appears while application is in tray");
		app.OpenBall();
		lock.Hide();
		Wait([&] { return !Visible(app.Ball()) && !Visible(app.panel); }, "unlock restores prior tray state");
		PostMessageW(app.panel, WM_CLOSE, 0, 0);
		app.Exited();
	}
	void SilentTraySession(const wchar_t* executable, bool lockedAtStartup) {
		Lock lock;
		if (lockedAtStartup) lock.Show();
		PanelShowObserver observer;
		App app(executable, L"--gui-tray");
		if (!lockedAtStartup) {
			const auto observeUntil = GetTickCount64() + 750;
			Wait([&] { return GetTickCount64() >= observeUntil; }, "observe silent startup for a lock detection interval");
			Check(!Visible(app.panel) && !Visible(app.Ball()), "silent startup stays hidden on an unlocked desktop");
			lock.Show();
		}
		Wait([&] { return Visible(app.Ball()) && !Visible(app.panel); },
			lockedAtStartup ? "silent startup detects an existing lock" : "silent startup keeps detecting new locks");
		Check(!observer.WasShown(app.process.dwProcessId), "no panel show event during silent startup");
		app.OpenBall();
		PostMessageW(app.panel, WM_SYSCOMMAND, SC_MINIMIZE, 0);
		Wait([&] { return Visible(app.Ball()) && !Visible(app.panel); }, "minimize goes back to the ball");
		app.OpenBall();
		lock.Hide();
		Wait([&] { return !Visible(app.Ball()) && !Visible(app.panel); }, "unlock restores the initial hidden tray state");

		const UINT taskbarCreated = RegisterWindowMessageW(L"TaskbarCreated");
		Check(taskbarCreated != 0, "register Explorer's taskbar notification");
		Send(app.panel, taskbarCreated);
		app.OpenFromTray();
		Check(Text(GetDlgItem(app.panel, IDC_LAUNCH_MONITOR_STATUS)) == L"监控：已停止",
			"silent startup leaves termination monitoring stopped");
		PostMessageW(app.panel, WM_CLOSE, 0, 0);
		app.Exited();
	}
	void SilentTrayWithBallDisabled(const wchar_t* executable, const SettingsGuard& settings) {
		settings.SetBallEnabled(0);
		Lock lock;
		lock.Show();
		PanelShowObserver observer;
		App app(executable, L"--gui-tray");
		const auto observeUntil = GetTickCount64() + 750;
		Wait([&] { return GetTickCount64() >= observeUntil; }, "observe silent startup with the automatic ball disabled");
		Check(!Visible(app.panel) && !Visible(app.Ball()) && !observer.WasShown(app.process.dwProcessId),
			"existing lock leaves the panel and ball hidden when automatic ball is disabled");
		app.OpenFromTray();
		Check(!Visible(app.Ball()), "opening the panel respects the disabled ball setting");
		PostMessageW(app.panel, WM_CLOSE, 0, 0);
		app.Exited();
	}
	void CheckDuplicateExited(HANDLE process) {
		const DWORD pid = GetProcessId(process);
		Check(pid != 0, "read duplicate process ID");
		Wait([&] { return WaitForSingleObject(process, 0) == WAIT_OBJECT_0; }, "duplicate launch returned");
		DWORD result = 1;
		Check(GetExitCodeProcess(process, &result) && result == 0, "duplicate launch exits successfully");
		Check(!Find(pid, L"#32770"), "duplicate launch has no remaining panel");
	}

	void RunScheduledTask(std::wstring_view name) {
		constexpr std::wstring_view prefix = L"HugoLaunchTool-S-1-";
		Check(name.starts_with(prefix) && name.size() > prefix.size() &&
			name.substr(prefix.size()).find_first_not_of(L"0123456789-") == std::wstring_view::npos,
			"test can run only the HugoLaunchTool login task");
		wchar_t systemDirectory[MAX_PATH]{};
		const UINT length = GetSystemDirectoryW(systemDirectory, MAX_PATH);
		Check(length && length < static_cast<UINT>(MAX_PATH), "find Windows system directory");
		const auto tool = std::wstring(systemDirectory, length) + L"\\schtasks.exe";
		auto command = L"\"" + tool + L"\" /Run /TN \"" + std::wstring(name) + L"\"";
		STARTUPINFOW startup{};
		startup.cb = sizeof(startup);
		PROCESS_INFORMATION process{};
		Check(CreateProcessW(tool.c_str(), command.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &startup, &process) != FALSE,
			"trigger the actual login task");
		const std::unique_ptr<void, decltype(&CloseHandle)> child(process.hProcess, CloseHandle);
		CloseHandle(process.hThread);
		Check(WaitForSingleObject(child.get(), 10000) == WAIT_OBJECT_0, "schtasks returns promptly");
		DWORD exit = 1;
		Check(GetExitCodeProcess(child.get(), &exit) && exit == 0, "Task Scheduler accepts the run request");
	}

	void VerifyScheduledPanelPermissions(HANDLE process, DWORD pid) {
		DWORD testSession = 0, panelSession = 0;
		Check(ProcessIdToSessionId(GetCurrentProcessId(), &testSession) && ProcessIdToSessionId(pid, &panelSession) &&
			panelSession == testSession, "scheduled panel uses the interactive test session");
		HANDLE rawToken = nullptr;
		Check(OpenProcessToken(process, TOKEN_QUERY, &rawToken) != FALSE, "open actual scheduled panel token");
		const std::unique_ptr<void, decltype(&CloseHandle)> token(rawToken, CloseHandle);
		DWORD uiAccess = 0, bytes = 0;
		TOKEN_ELEVATION elevation{};
		Check(GetTokenInformation(token.get(), TokenUIAccess, &uiAccess, sizeof(uiAccess), &bytes) && uiAccess,
			"Task Scheduler launch granted actual UIAccess");
		Check(GetTokenInformation(token.get(), TokenElevation, &elevation, sizeof(elevation), &bytes) && elevation.TokenIsElevated,
			"Task Scheduler launch granted actual administrator rights");
	}

	void ScheduledLoginSession(const wchar_t* installed, std::wstring_view task, bool lockedAtStartup) {
		InstalledQuery query{ std::filesystem::absolute(installed).wstring() };
		EnumWindows(FindInstalledCallback, reinterpret_cast<LPARAM>(&query));
		Check(!query.window, "start the scheduled test without an installed panel");
		Lock lock;
		if (lockedAtStartup) lock.Show();
		PanelShowObserver observer;
		RunScheduledTask(task);
		Wait([&] { EnumWindows(FindInstalledCallback, reinterpret_cast<LPARAM>(&query)); return query.window && IsWindow(query.window); },
			"Task Scheduler started the installed panel");
		const HWND panel = query.window;
		DWORD pid = 0;
		GetWindowThreadProcessId(panel, &pid);
		const std::unique_ptr<void, decltype(&CloseHandle)> process(
			OpenProcess(SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid), CloseHandle);
		Check(process != nullptr, "open the scheduled panel process");
		VerifyScheduledPanelPermissions(process.get(), pid);
		const auto ball = [&] { return Find(pid, HugoLaunchTool::kFloatingBallClass); };
		Wait([&] { return Text(GetDlgItem(panel, IDC_LAUNCH_MONITOR_STATUS)) == L"监控：已停止"; },
			"scheduled startup leaves process monitoring stopped");
		if (!lockedAtStartup) {
			RunScheduledTask(task);
			const auto observeUntil = GetTickCount64() + 750;
			Wait([&] { return GetTickCount64() >= observeUntil; }, "observe the unlocked desktop after repeated trigger");
			Check(!Visible(panel) && !Visible(ball()), "unlocked scheduled startup stays hidden");
			InstalledQuery panels{ query.path, nullptr, true };
			EnumWindows(FindInstalledCallback, reinterpret_cast<LPARAM>(&panels));
			Check(panels.panels == 1 && panels.window == panel, "repeated scheduled trigger leaves just the original panel");
			lock.Show();
		}
		Wait([&] { return Visible(ball()) && !Visible(panel); }, lockedAtStartup
			? "scheduled startup shows a ball for a preexisting simulated lock"
			: "simulated lock appearing after scheduled startup shows the ball");
		Check(!observer.WasShown(pid), "no panel show event before the user opens it");
		ClickLockBall(ball());
		Wait([&] { return Visible(panel) && !Visible(ball()); }, "scheduled panel opens from the ball");
		lock.Hide();
		Wait([&] { return !Visible(ball()) && !Visible(panel); }, "scheduled panel returns to tray after the simulated lock ends");

		const UINT taskbarCreated = RegisterWindowMessageW(L"TaskbarCreated");
		Check(taskbarCreated != 0, "register Explorer taskbar notification");
		Send(panel, taskbarCreated);
		OpenTrayPanel(panel);
		PostMessageW(panel, WM_CLOSE, 0, 0);
		Wait([&] { return WaitForSingleObject(process.get(), 0) == WAIT_OBJECT_0; }, "scheduled panel exits after closing");
		DWORD code = 1;
		Check(GetExitCodeProcess(process.get(), &code) && code == 0, "scheduled panel exits successfully");
	}

	void SingleInstanceSession(const wchar_t* executable) {
		App app(executable, L"--gui-tray");
		const HWND original = app.panel;
		const std::unique_ptr<void, decltype(&CloseHandle)> first(StartApp(executable, L"--gui-tray"), CloseHandle);
		const std::unique_ptr<void, decltype(&CloseHandle)> second(StartApp(executable, L"--gui-tray"), CloseHandle);
		CheckDuplicateExited(first.get());
		CheckDuplicateExited(second.get());
		Check(!Visible(original), "duplicate silent launches leave the existing panel hidden");

		const std::unique_ptr<void, decltype(&CloseHandle)> manual(StartApp(executable, L"--gui"), CloseHandle);
		CheckDuplicateExited(manual.get());
		Wait([&] { return Visible(original); }, "a manual launch opens the first instance");
		PostMessageW(original, WM_CLOSE, 0, 0);
		app.Exited();
	}

	void WaitForLoginTaskButton(const App& app, const wchar_t* label) {
		const HWND button = GetDlgItem(app.panel, IDC_LAUNCH_STARTUP);
		try {
			Wait([&] { return IsWindowEnabled(button) && Text(button) == label; }, "login task button reflects the actual task state");
		}
		catch (...) {
			const auto details = L"Expected button: " + std::wstring(label) + L", actual: " + Text(button) +
				L", details: " + Text(GetDlgItem(app.panel, IDC_LAUNCH_DETAILS));
			const int length = static_cast<int>(details.size());
			const int bytes = WideCharToMultiByte(CP_UTF8, 0, details.data(), length, nullptr, 0, nullptr, nullptr);
			std::string utf8(bytes, '\0');
			WideCharToMultiByte(CP_UTF8, 0, details.data(), length, utf8.data(), bytes, nullptr, nullptr);
			std::cerr << utf8 << '\n';
			throw;
		}
	}

	void LoginTaskSession(const wchar_t* portable, const wchar_t* installed) {
		{
			App app(portable);
			WaitForLoginTaskButton(app, L"创建登录任务");
			Send(GetDlgItem(app.panel, IDC_LAUNCH_STARTUP), BM_CLICK);
			WaitForLoginTaskButton(app, L"关闭登录任务");
			PostMessageW(app.panel, WM_CLOSE, 0, 0);
			app.Exited();
		}
		App app(installed);
		WaitForLoginTaskButton(app, L"关闭登录任务");
		Send(GetDlgItem(app.panel, IDC_LAUNCH_STARTUP), BM_CLICK);
		WaitForLoginTaskButton(app, L"启用登录任务");
		Send(GetDlgItem(app.panel, IDC_LAUNCH_STARTUP), BM_CLICK);
		WaitForLoginTaskButton(app, L"关闭登录任务");
		PostMessageW(app.panel, WM_CLOSE, 0, 0);
		app.Exited();
	}

	void ChangeLoginTaskFromDialog(const wchar_t* executable, const wchar_t* before, int choice, const wchar_t* after) {
		App app(executable);
		WaitForLoginTaskButton(app, before);
		PostMessageW(GetDlgItem(app.panel, IDC_LAUNCH_STARTUP), BM_CLICK, 0, 0);
		Wait([&] { return Visible(OwnedDialog(app.panel)); }, "repair or disable choice opens");
		Send(OwnedDialog(app.panel), WM_COMMAND, MAKEWPARAM(choice, BN_CLICKED));
		WaitForLoginTaskButton(app, after);
		PostMessageW(app.panel, WM_CLOSE, 0, 0);
		app.Exited();
	}
	void ExistingLockSession(const wchar_t* executable) {
		Lock lock; lock.Show();
		App app(executable);
		Wait([&] { return Visible(app.Ball()) && !Visible(app.panel); }, "startup during lock displays ball");
		app.OpenBall();
		Send(GetDlgItem(app.panel, IDC_LAUNCH_AUTO_BALL), BM_CLICK);
		Wait([&] { return Visible(app.panel) && !Visible(app.Ball()) &&
			!(GetWindowLongPtrW(app.panel, GWL_EXSTYLE) & WS_EX_TOPMOST); }, "disabling option restores ordinary mode while lock remains");
		Send(GetDlgItem(app.panel, IDC_LAUNCH_AUTO_BALL), BM_CLICK);
		Wait([&] { return Visible(app.Ball()) && !Visible(app.panel); }, "reenabling option resumes lock detection");
		PostMessageW(app.Ball(), WM_CLOSE, 0, 0);
		app.Exited();
	}
	void HandoffSession(const wchar_t* portable, const wchar_t* installed) {
		App original(portable);
		Wait([&] { return Visible(original.panel); }, "portable panel ready for UIAccess handoff");
		Check(Text(GetDlgItem(original.panel, IDC_LAUNCH_PERMISSION)) == L"权限：管理员", "handoff integration test uses an administrator");
		Send(GetDlgItem(original.panel, IDC_LAUNCH_MONITOR), BM_CLICK);
		Wait([&] { return Text(GetDlgItem(original.panel, IDC_LAUNCH_MONITOR_STATUS)).find(L"运行中") != std::wstring::npos; }, "monitor running before UIAccess handoff");
		Send(GetDlgItem(original.panel, IDC_LAUNCH_REQUEST_UIACCESS), BM_CLICK);
		original.Exited();
		InstalledQuery query{ std::filesystem::absolute(installed).wstring() };
		Wait([&] { EnumWindows(FindInstalledCallback, reinterpret_cast<LPARAM>(&query)); return Visible(query.window); }, "signed UIAccess successor created its panel");
		DWORD pid = 0;
		GetWindowThreadProcessId(query.window, &pid);
		const HANDLE process = OpenProcess(SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION | PROCESS_TERMINATE, FALSE, pid);
		Check(process != nullptr, "open successor process");
		struct Cleanup {
			HANDLE process; HWND window;
			~Cleanup() {
				if (WaitForSingleObject(process, 0) != WAIT_OBJECT_0) { TerminateProcess(process, 99); WaitForSingleObject(process, 5000); }
				CloseHandle(process);
			}
		} cleanup{ process, query.window };
		Wait([&] { return Text(GetDlgItem(query.window, IDC_LAUNCH_UIACCESS)) == L"UIAccess：已启用"; }, "successor confirms actual UIAccess");
		Wait([&] { return Text(GetDlgItem(query.window, IDC_LAUNCH_MONITOR_STATUS)).find(L"运行中") != std::wstring::npos; }, "monitor resumes after old operation lock is released");
		PostMessageW(query.window, WM_CLOSE, 0, 0);
		Wait([&] { return OwnedDialog(query.window) != nullptr; }, "successor retains normal-mode close confirmation");
		Send(OwnedDialog(query.window), WM_COMMAND, MAKEWPARAM(IDC_LAUNCH_CLOSE_EXIT, BN_CLICKED));
		Wait([&] { return WaitForSingleObject(process, 0) == WAIT_OBJECT_0; }, "UIAccess successor cleanly stopped monitoring and exited");
	}

	void SilentTakeoverSession(const wchar_t* portable, const wchar_t* installed) {
		App original(portable);
		Wait([&] { return Visible(original.panel); }, "original panel visible before silent takeover");
		Check(Text(GetDlgItem(original.panel, IDC_LAUNCH_PERMISSION)) == L"权限：管理员", "takeover test starts with an administrator");
		Send(GetDlgItem(original.panel, IDC_LAUNCH_MONITOR), BM_CLICK);
		Wait([&] { return Text(GetDlgItem(original.panel, IDC_LAUNCH_MONITOR_STATUS)).find(L"运行中") != std::wstring::npos; },
			"original monitoring was explicitly enabled");
		PostMessageW(original.panel, WM_SYSCOMMAND, SC_MINIMIZE, 0);
		Wait([&] { return !Visible(original.panel); }, "original panel is in the tray");

		App successor(installed, L"--gui-tray", L"runas");
		original.Exited();
		Check(Text(GetDlgItem(successor.panel, IDC_LAUNCH_UIACCESS)) == L"UIAccess：已启用" &&
			Text(GetDlgItem(successor.panel, IDC_LAUNCH_PERMISSION)) == L"权限：管理员", "silent successor has both required permissions");
		Wait([&] { return Text(GetDlgItem(successor.panel, IDC_LAUNCH_MONITOR_STATUS)).find(L"运行中") != std::wstring::npos; },
			"silent successor resumes manually enabled monitoring");
		Check(!Visible(successor.panel), "silent takeover keeps the original tray state");
		const std::unique_ptr<void, decltype(&CloseHandle)> duplicate(StartApp(installed, L"--gui-tray", L"runas"), CloseHandle);
		CheckDuplicateExited(duplicate.get());
		Check(!Visible(successor.panel), "the signed instance is not replaced by another identical launch");
		successor.OpenFromTray();
		Send(GetDlgItem(successor.panel, IDC_LAUNCH_MONITOR), BM_CLICK);
		Wait([&] { return Text(GetDlgItem(successor.panel, IDC_LAUNCH_MONITOR_STATUS)) == L"监控：已停止"; },
			"resumed monitoring can be stopped");
		PostMessageW(successor.panel, WM_CLOSE, 0, 0);
		successor.Exited();
	}
}

int wmain(int argc, wchar_t** argv) {
	SetProcessDPIAware();
	if (argc < 2 || argc > 4) { std::cerr << "Usage: FloatingBallUiTests.exe <HugoLaunchTool.exe> [--require-uiaccess | --handoff <installed.exe>]\n"; return 2; }
	requireUiAccess = argc == 3 && std::wstring(argv[2]) == L"--require-uiaccess";
	try {
		SettingsGuard settings;
		if (argc == 4 && (std::wstring_view(argv[2]) == L"--scheduled-login" || std::wstring_view(argv[2]) == L"--scheduled-login-with-lock")) {
			ScheduledLoginSession(argv[1], argv[3], std::wstring_view(argv[2]) == L"--scheduled-login-with-lock");
			std::cout << "PASS: " << checks << " scheduled tray, lock, session and token checks\n";
			return 0;
		}
		if (argc == 4 && std::wstring(argv[2]) == L"--login-task") {
			LoginTaskSession(argv[1], argv[3]);
			std::cout << "PASS: " << checks << " login task panel checks\n";
			return 0;
		}
		if (argc == 3 && std::wstring(argv[2]) == L"--repair-login-task") {
			ChangeLoginTaskFromDialog(argv[1], L"修复登录任务", IDYES, L"关闭登录任务");
			std::cout << "PASS: " << checks << " login task repair checks\n";
			return 0;
		}
		if (argc == 3 && std::wstring(argv[2]) == L"--disable-legacy-login") {
			ChangeLoginTaskFromDialog(argv[1], L"迁移旧自启动", IDNO, L"启用登录任务");
			std::cout << "PASS: " << checks << " legacy login disable checks\n";
			return 0;
		}
		if (argc == 3 && std::wstring(argv[2]) == L"--expect-login-repair") {
			App app(argv[1]);
			WaitForLoginTaskButton(app, L"修复登录任务");
			PostMessageW(app.panel, WM_CLOSE, 0, 0);
			app.Exited();
			std::cout << "PASS: panel reports an invalid scheduled launch target\n";
			return 0;
		}
		if (argc == 4 && std::wstring(argv[2]) == L"--handoff") {
			HandoffSession(argv[1], argv[3]);
			SilentTakeoverSession(argv[1], argv[3]);
			std::cout << "PASS: " << checks << " UIAccess handoff checks\n";
			return 0;
		}
		VisibleSession(argv[1]);
		TraySession(argv[1]);
		ExistingLockSession(argv[1]);
		if (std::filesystem::path(argv[1]).extension() != L".lnk") {
			SingleInstanceSession(argv[1]);
			SilentTraySession(argv[1], false);
			SilentTraySession(argv[1], true);
			SilentTrayWithBallDisabled(argv[1], settings);
		}
		std::cout << "PASS: " << checks << " floating ball GUI checks\n";
		return 0;
	}
	catch (const std::exception& error) { std::cerr << "FAIL: " << error.what() << '\n'; return 1; }
}
