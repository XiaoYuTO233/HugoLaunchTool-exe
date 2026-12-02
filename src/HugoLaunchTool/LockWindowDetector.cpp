#include "LockWindowDetector.h"
#include "DpiContext.h"

#include <dwmapi.h>

#include <algorithm>
#include <cstdint>
#include <sstream>
#include <string_view>
#include <unordered_map>
#include <utility>

namespace HugoLaunchTool {
	namespace {
		std::wstring ReadTitle(HWND window, DWORD& error) {
			SetLastError(ERROR_SUCCESS);
			const int length = GetWindowTextLengthW(window);
			error = GetLastError();
			if (!length && error != ERROR_SUCCESS) return {};
			// Leave room for a title changed between the length query and the read.
			std::vector<wchar_t> buffer((std::min)(32768, (std::max)(512, length + 1)));
			SetLastError(ERROR_SUCCESS);
			const int copied = GetWindowTextW(window, buffer.data(), static_cast<int>(buffer.size()));
			error = copied ? ERROR_SUCCESS : GetLastError();
			return { buffer.data(), static_cast<std::size_t>(copied) };
		}

		struct ProcessInfo { std::wstring path; DWORD error = ERROR_SUCCESS; };

		ProcessInfo ReadProcess(DWORD pid) {
			const HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
			if (!process) return { {}, GetLastError() };
			std::wstring path(32768, L'\0');
			DWORD size = static_cast<DWORD>(path.size());
			const BOOL read = QueryFullProcessImageNameW(process, 0, path.data(), &size);
			const DWORD error = read ? ERROR_SUCCESS : GetLastError();
			CloseHandle(process);
			if (!read) return { {}, error };
			path.resize(size);
			return { std::move(path), ERROR_SUCCESS };
		}

		struct ScanContext {
			WindowScanResult result;
			std::unordered_map<DWORD, ProcessInfo> processes;
			std::exception_ptr failure;
		};

		WindowDiagnostic InspectWindow(HWND handle, ScanContext& context) {
			WindowDiagnostic item;
			item.window = handle;
			GetWindowThreadProcessId(handle, &item.processId);
			item.ownProcess = item.processId == GetCurrentProcessId();
			item.visible = IsWindowVisible(handle) != FALSE;
			item.minimized = IsIconic(handle) != FALSE;
			item.topmost = (GetWindowLongPtrW(handle, GWL_EXSTYLE) & WS_EX_TOPMOST) != 0;
			DWORD cloaked = 0;
			item.cloakStatus = DwmGetWindowAttribute(handle, DWMWA_CLOAKED, &cloaked, sizeof(cloaked));
			if (SUCCEEDED(item.cloakStatus)) {
				item.cloaked = cloaked != 0;
			}
			// Avoid sending synchronous WM_GETTEXT messages to our UI thread from its diagnostic worker.
			if (!item.ownProcess) item.title = ReadTitle(handle, item.titleError);
			wchar_t className[256]{};
			SetLastError(ERROR_SUCCESS);
			if (GetClassNameW(handle, className, 256)) item.className = className;
			else item.classError = GetLastError();

			auto [entry, inserted] = context.processes.try_emplace(item.processId);
			if (inserted) entry->second = ReadProcess(item.processId);
			item.processPath = entry->second.path;
			item.processError = entry->second.error;
			item.hasGeometry = GetWindowRect(handle, &item.windowRect) != FALSE;
			if (!item.hasGeometry) item.geometryError = GetLastError();
			const HMONITOR monitor = MonitorFromWindow(handle, MONITOR_DEFAULTTONEAREST);
			MONITORINFOEXW info{};
			info.cbSize = sizeof(info);
			item.hasMonitor = monitor && GetMonitorInfoW(monitor, reinterpret_cast<MONITORINFO*>(&info));
			if (item.hasMonitor) {
				item.monitorName = info.szDevice;
				item.monitorRect = info.rcMonitor;
			}
			else item.monitorError = monitor ? GetLastError() : ERROR_NOT_FOUND;
			item.valid = IsWindow(handle) != FALSE;
			return item;
		}

		BOOL CALLBACK InspectCallback(HWND window, LPARAM parameter) noexcept {
			auto& context = *reinterpret_cast<ScanContext*>(parameter);
			try { context.result.windows.push_back(InspectWindow(window, context)); }
			catch (...) {
				context.failure = std::current_exception();
				SetLastError(ERROR_CANCELLED);
				return FALSE;
			}
			return TRUE;
		}

		struct FindContext {
			LockWindowObservation result;
			std::exception_ptr failure;
		};

		BOOL CALLBACK FindCallback(HWND handle, LPARAM parameter) noexcept {
			auto& context = *reinterpret_cast<FindContext*>(parameter);
			try {
				DWORD pid = 0;
				if (!GetWindowThreadProcessId(handle, &pid) || pid == GetCurrentProcessId() ||
					!IsWindowVisible(handle) || IsIconic(handle)) return TRUE;
				DWORD error = 0;
				if (ReadTitle(handle, error) != kLockWindowTitle || error) return TRUE;
				DWORD cloaked = 0;
				if (SUCCEEDED(DwmGetWindowAttribute(handle, DWMWA_CLOAKED, &cloaked, sizeof(cloaked))) && cloaked) return TRUE;
				RECT bounds{};
				MONITORINFO monitor{};
				monitor.cbSize = sizeof(monitor);
				if (!GetWindowRect(handle, &bounds) ||
					!GetMonitorInfoW(MonitorFromWindow(handle, MONITOR_DEFAULTTONEAREST), &monitor)) {
					context.result.error = GetLastError();
					if (!context.result.error) context.result.error = ERROR_GEN_FAILURE;
					return TRUE;
				}
				DWORD currentPid = 0;
				if (CoversMonitor(bounds, monitor.rcMonitor) && GetWindowThreadProcessId(handle, &currentPid) &&
					currentPid == pid && IsWindowVisible(handle) && !IsIconic(handle)) {
					context.result.target = LockWindowTarget{ handle, pid, monitor.rcMonitor };
					context.result.error = ERROR_SUCCESS;
					return FALSE;
				}
			}
			catch (...) { context.failure = std::current_exception(); return FALSE; }
			return TRUE;
		}

		const wchar_t* ReasonText(WindowMatchReason reason) {
			switch (reason) {
			case WindowMatchReason::Matched: return L"匹配：标题为希沃管家且覆盖所在显示器";
			case WindowMatchReason::OwnProcess: return L"排除：本程序窗口（不读取标题）";
			case WindowMatchReason::InvalidWindow: return L"排除：窗口已失效";
			case WindowMatchReason::Hidden: return L"排除：窗口不可见";
			case WindowMatchReason::Minimized: return L"排除：窗口已最小化";
			case WindowMatchReason::Cloaked: return L"排除：窗口被 DWM 隐藏";
			case WindowMatchReason::TitleUnavailable: return L"无法判断：读取标题失败";
			case WindowMatchReason::DifferentTitle: return L"排除：标题不等于希沃管家";
			case WindowMatchReason::GeometryUnavailable: return L"无法判断：读取窗口矩形失败";
			case WindowMatchReason::MonitorUnavailable: return L"无法判断：读取显示器失败";
			case WindowMatchReason::NotFullscreen: return L"排除：未覆盖所在显示器";
			}
			return L"未知";
		}

		std::wstring Quote(std::wstring_view value) {
			std::wstring quoted = L"\"";
			for (const auto ch : value) {
				if (ch == L'\r') quoted += L"\\r";
				else if (ch == L'\n') quoted += L"\\n";
				else if (ch == L'\t') quoted += L"\\t";
				else if (ch == L'\"' || ch == L'\\') { quoted += L'\\'; quoted += ch; }
				else quoted += ch;
			}
			return quoted + L"\"";
		}

		void WriteRect(std::wostream& output, const RECT& rect) {
			output << L'(' << rect.left << L',' << rect.top << L',' << rect.right << L',' << rect.bottom << L')';
		}
	}

	bool CoversMonitor(const RECT& window, const RECT& monitor, int tolerance) noexcept {
		if (window.right <= window.left || window.bottom <= window.top ||
			monitor.right <= monitor.left || monitor.bottom <= monitor.top || tolerance < 0) return false;
		const auto edgesMatch = [tolerance](LONG a, LONG b) {
			const auto difference = static_cast<std::int64_t>(a) - b;
			return difference >= -static_cast<std::int64_t>(tolerance) && difference <= tolerance;
		};
		return edgesMatch(window.left, monitor.left) && edgesMatch(window.top, monitor.top) &&
			edgesMatch(window.right, monitor.right) && edgesMatch(window.bottom, monitor.bottom);
	}

	WindowMatchReason EvaluateLockWindow(const WindowDiagnostic& window) noexcept {
		if (window.ownProcess) return WindowMatchReason::OwnProcess;
		if (!window.valid) return WindowMatchReason::InvalidWindow;
		if (!window.visible) return WindowMatchReason::Hidden;
		if (window.minimized) return WindowMatchReason::Minimized;
		if (window.cloaked) return WindowMatchReason::Cloaked;
		if (window.titleError) return WindowMatchReason::TitleUnavailable;
		if (window.title != kLockWindowTitle) return WindowMatchReason::DifferentTitle;
		if (!window.hasGeometry) return WindowMatchReason::GeometryUnavailable;
		if (!window.hasMonitor) return WindowMatchReason::MonitorUnavailable;
		if (!CoversMonitor(window.windowRect, window.monitorRect)) return WindowMatchReason::NotFullscreen;
		return WindowMatchReason::Matched;
	}

	WindowScanResult ScanTopLevelWindows() {
		const PhysicalCoordinates coordinates;
		ScanContext context;
		context.result.dpiError = coordinates.error;
		SetLastError(ERROR_SUCCESS);
		if (!EnumWindows(InspectCallback, reinterpret_cast<LPARAM>(&context))) {
			context.result.enumerationError = GetLastError();
			if (!context.result.enumerationError) context.result.enumerationError = ERROR_GEN_FAILURE;
		}
		if (context.failure) std::rethrow_exception(context.failure);
		return std::move(context.result);
	}

	LockWindowObservation FindLockWindow() {
		const PhysicalCoordinates coordinates;
		if (coordinates.error) return { {}, coordinates.error };
		FindContext context;
		SetLastError(ERROR_SUCCESS);
		const BOOL completed = EnumWindows(FindCallback, reinterpret_cast<LPARAM>(&context));
		if (context.failure) std::rethrow_exception(context.failure);
		// A FALSE return is expected when the callback stops after finding a target.
		if (!completed && !context.result.target) {
			context.result.error = GetLastError();
			if (!context.result.error) context.result.error = ERROR_GEN_FAILURE;
		}
		return context.result;
	}

	std::wstring FormatWindowDiagnostics(const WindowScanResult& scan) {
		const auto matches = std::count_if(scan.windows.begin(), scan.windows.end(), [](const auto& window) {
			return EvaluateLockWindow(window) == WindowMatchReason::Matched;
		});
		std::wostringstream output;
		output << L"窗口检测诊断：顶层窗口 " << scan.windows.size() << L" 个，匹配候选 " << matches << L" 个\r\n"
			<< L"规则：标题精确等于“希沃管家”、可见、未最小化且覆盖所在显示器；四边容差 8 个物理像素。\r\n"
			<< L"类名和进程路径仅用于诊断；候选不等同于已经确认的锁屏。仅枚举当前桌面的顶层窗口。\r\n";
		if (scan.enumerationError) output << L"枚举失败，以下为不完整结果；错误码 " << scan.enumerationError << L"\r\n";
		if (scan.dpiError) output << L"无法切换物理坐标上下文，全屏判断仅供参考；错误码 " << scan.dpiError << L"\r\n";
		for (const auto& window : scan.windows) {
			output << L"\r\nHWND=0x" << std::hex << reinterpret_cast<std::uintptr_t>(window.window) << std::dec
				<< L" PID=" << window.processId << L" 标题=" << Quote(window.title)
				<< L" 类名=" << Quote(window.className) << L"\r\n进程=" << Quote(window.processPath)
				<< L" 可见=" << window.visible << L" 最小化=" << window.minimized << L" 置顶=" << window.topmost
				<< L" DWM隐藏=" << window.cloaked << L"\r\n窗口矩形=";
			WriteRect(output, window.windowRect);
			output << L" 显示器=" << Quote(window.monitorName) << L" 屏幕矩形=";
			WriteRect(output, window.monitorRect);
			output << L"\r\n结果：" << ReasonText(EvaluateLockWindow(window)) << L"\r\n";
			const std::pair<const wchar_t*, DWORD> errors[] = {
				{L"读取标题", window.titleError}, {L"读取类名", window.classError}, {L"读取进程路径", window.processError},
				{L"读取窗口矩形", window.geometryError}, {L"读取显示器", window.monitorError}
			};
			for (const auto& [stage, code] : errors) if (code) output << stage << L"失败，错误码 " << code << L"\r\n";
			if (FAILED(window.cloakStatus)) output << L"查询 DWM 隐藏状态失败，HRESULT " << window.cloakStatus << L"\r\n";
		}
		return output.str();
	}
}
