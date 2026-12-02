#include "LockWindowDetector.h"

#include <algorithm>
#include <iostream>
#include <stdexcept>
#include <string>

using namespace HugoLaunchTool;

namespace {
	int checks = 0;
	void Check(bool condition, const char* message) {
		++checks;
		if (!condition) throw std::runtime_error(message);
	}

	void TestRules() {
		const RECT secondary{ -1920, -200, 0, 880 };
		Check(CoversMonitor(secondary, secondary), "secondary monitor with negative coordinates");
		Check(!CoversMonitor({ 0, 0, 1920, 1080 }, secondary), "same dimensions at another position must fail");
		Check(!CoversMonitor({ -1800, -200, 120, 880 }, secondary), "offset fullscreen-sized window must fail");
		Check(CoversMonitor({ -1928, -208, 8, 888 }, secondary), "frame tolerance includes all four edges");
		Check(!CoversMonitor({ -1929, -200, 0, 880 }, secondary), "outside tolerance must fail");
		Check(!CoversMonitor({}, {}), "empty rectangles must fail");
		Check(!CoversMonitor(secondary, secondary, -1), "negative tolerance must fail");

		WindowDiagnostic item;
		item.valid = item.visible = item.hasGeometry = item.hasMonitor = true;
		item.title = kLockWindowTitle;
		item.windowRect = item.monitorRect = secondary;
		Check(EvaluateLockWindow(item) == WindowMatchReason::Matched, "exact title without topmost or process name is accepted");
		item.className = L"EWinLock";
		item.title = L"Other application";
		Check(EvaluateLockWindow(item) == WindowMatchReason::DifferentTitle, "class name must not substitute for title");
		item.title = L"希沃管家 - test";
		Check(EvaluateLockWindow(item) == WindowMatchReason::DifferentTitle, "title prefix is not an exact match");
		item.title = kLockWindowTitle;
		item.ownProcess = true;
		Check(EvaluateLockWindow(item) == WindowMatchReason::OwnProcess, "exclude our own windows");
		item.ownProcess = false;
		item.titleError = ERROR_ACCESS_DENIED;
		Check(EvaluateLockWindow(item) == WindowMatchReason::TitleUnavailable, "title read error is not a title mismatch");
		item.titleError = 0;
		item.hasMonitor = false;
		Check(EvaluateLockWindow(item) == WindowMatchReason::MonitorUnavailable, "monitor failure is distinguishable");
		item.hasMonitor = true;
		item.cloaked = true;
		Check(EvaluateLockWindow(item) == WindowMatchReason::Cloaked, "cloaked windows must be excluded");

		WindowScanResult scan;
		item.title = L"title\r\nwith\"quotes";
		scan.windows.push_back(item);
		scan.enumerationError = ERROR_ACCESS_DENIED;
		const auto report = FormatWindowDiagnostics(scan);
		Check(report.find(L"title\\r\\nwith\\\"quotes") != std::wstring::npos, "report escapes embedded control characters");
		Check(report.find(L"不完整结果") != std::wstring::npos, "partial enumeration must be labelled");
	}

	int RunFixture(const wchar_t* eventName) {
		WNDCLASSW klass{};
		klass.lpfnWndProc = DefWindowProcW;
		klass.hInstance = GetModuleHandleW(nullptr);
		klass.lpszClassName = L"HugoLaunchTool.DiagnosticFixture";
		if (!RegisterClassW(&klass)) return 10;
		MONITORINFO info{};
		info.cbSize = sizeof(info);
		if (!GetMonitorInfoW(MonitorFromPoint({ 0, 0 }, MONITOR_DEFAULTTOPRIMARY), &info)) return 11;
		const auto& r = info.rcMonitor;
		const auto create = [&](const wchar_t* title, bool shown, bool fullscreen, bool minimized) {
			const HWND window = CreateWindowExW(0, klass.lpszClassName, title, WS_POPUP,
				r.left, r.top, fullscreen ? r.right - r.left : 300,
				fullscreen ? r.bottom - r.top : 200, nullptr, nullptr, klass.hInstance, nullptr);
			if (!window) return false;
			if (shown) ShowWindow(window, minimized ? SW_SHOWMINNOACTIVE : SW_SHOWNOACTIVATE);
			return true;
		};
		if (!create(kLockWindowTitle, true, true, false) ||
			!create(kLockWindowTitle, false, true, false) ||
			!create(kLockWindowTitle, true, false, false) ||
			!create(kLockWindowTitle, true, true, true) ||
			!create(L"希沃管家 - test", true, true, false)) return 12;
		const HANDLE event = OpenEventW(EVENT_MODIFY_STATE, FALSE, eventName);
		if (!event) return 13;
		SetEvent(event);
		CloseHandle(event);
		MSG message{};
		while (GetMessageW(&message, nullptr, 0, 0) > 0) {
			TranslateMessage(&message);
			DispatchMessageW(&message);
		}
		return 0;
	}

	struct Fixture {
		HANDLE event = nullptr;
		PROCESS_INFORMATION process{};
		~Fixture() {
			if (process.hProcess) {
				PostThreadMessageW(process.dwThreadId, WM_QUIT, 0, 0);
				if (WaitForSingleObject(process.hProcess, 5000) == WAIT_TIMEOUT) {
					TerminateProcess(process.hProcess, 99);
					WaitForSingleObject(process.hProcess, 5000);
				}
				CloseHandle(process.hThread);
				CloseHandle(process.hProcess);
			}
			if (event) CloseHandle(event);
		}
	};

	void TestRealWindows() {
		Fixture fixture;
		const auto eventName = L"Local\\HugoLaunchTool.DiagnosticsTest." + std::to_wstring(GetCurrentProcessId());
		fixture.event = CreateEventW(nullptr, TRUE, FALSE, eventName.c_str());
		Check(fixture.event != nullptr, "create fixture readiness event");
		wchar_t path[32768]{};
		Check(GetModuleFileNameW(nullptr, path, 32768) != 0, "locate test executable");
		auto command = L"\"" + std::wstring(path) + L"\" --fixture " + eventName;
		STARTUPINFOW startup{};
		startup.cb = sizeof(startup);
		Check(CreateProcessW(path, command.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr,
			&startup, &fixture.process) != FALSE, "launch external window owner");
		const HANDLE waits[] = { fixture.event, fixture.process.hProcess };
		Check(WaitForMultipleObjects(2, waits, FALSE, 15000) == WAIT_OBJECT_0, "fixture windows became ready");

		const auto scan = ScanTopLevelWindows();
		Check(scan.enumerationError == ERROR_SUCCESS, "EnumWindows succeeds");
		Check(scan.dpiError == ERROR_SUCCESS, "physical coordinate context succeeds");
		const auto observation = FindLockWindow();
		Check(observation.error == ERROR_SUCCESS, "stopping enumeration on a matching window is not an error");
		Check(observation.target && observation.target->processId == fixture.process.dwProcessId,
			"lightweight polling finds the real external exact-title fullscreen window");
		int found = 0, matched = 0, hidden = 0, minimized = 0, nonFullscreen = 0, wrongTitle = 0;
		for (const auto& item : scan.windows) {
			if (item.processId != fixture.process.dwProcessId) continue;
			Check(item.classError == 0 && !item.className.empty(), "cross-process class name");
			// Windows may also create IME/helper top-level windows for this process.
			if (item.className != L"HugoLaunchTool.DiagnosticFixture") continue;
			++found;
			Check(item.processError == 0 && !item.processPath.empty(), "cross-process executable path");
			const auto reason = EvaluateLockWindow(item);
			matched += reason == WindowMatchReason::Matched;
			hidden += reason == WindowMatchReason::Hidden;
			minimized += reason == WindowMatchReason::Minimized;
			nonFullscreen += reason == WindowMatchReason::NotFullscreen;
			wrongTitle += reason == WindowMatchReason::DifferentTitle;
		}
		Check(found == 5, "enumerate all five external top-level windows");
		Check(matched == 1 && hidden == 1 && minimized == 1 && nonFullscreen == 1 && wrongTitle == 1,
			"only the visible exact-title fullscreen window matches");
		const auto report = FormatWindowDiagnostics(scan);
		Check(report.find(L"HugoLaunchTool.DiagnosticFixture") != std::wstring::npos, "report includes external class");
		Check(report.find(kLockWindowTitle) != std::wstring::npos, "report preserves Chinese titles");
	}
}

int wmain(int argc, wchar_t** argv) {
	SetProcessDPIAware();
	if (argc == 3 && std::wstring(argv[1]) == L"--fixture") return RunFixture(argv[2]);
	try {
		TestRules();
		TestRealWindows();
		std::cout << "PASS: " << checks << " window diagnostic checks\n";
		return 0;
	}
	catch (const std::exception& error) {
		std::cerr << "FAIL: " << error.what() << '\n';
		return 1;
	}
}
