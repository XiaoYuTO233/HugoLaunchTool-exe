#pragma once

#include <windows.h>

#include <exception>
#include <optional>
#include <string>
#include <vector>

namespace HugoLaunchTool {

	inline constexpr wchar_t kLockWindowTitle[] = L"希沃管家";

	enum class WindowMatchReason {
		Matched, OwnProcess, InvalidWindow, Hidden, Minimized, Cloaked,
		TitleUnavailable, DifferentTitle, GeometryUnavailable, MonitorUnavailable, NotFullscreen
	};

	struct WindowDiagnostic {
		HWND window = nullptr;
		DWORD processId = 0;
		std::wstring title;
		std::wstring className;
		std::wstring processPath;
		std::wstring monitorName;
		RECT windowRect{};
		RECT monitorRect{};
		bool valid = false;
		bool ownProcess = false;
		bool visible = false;
		bool minimized = false;
		bool topmost = false;
		bool cloaked = false;
		bool hasGeometry = false;
		bool hasMonitor = false;
		DWORD titleError = ERROR_SUCCESS;
		DWORD classError = ERROR_SUCCESS;
		DWORD processError = ERROR_SUCCESS;
		DWORD geometryError = ERROR_SUCCESS;
		DWORD monitorError = ERROR_SUCCESS;
		HRESULT cloakStatus = S_OK;
	};

	struct WindowScanResult {
		std::vector<WindowDiagnostic> windows;
		DWORD enumerationError = ERROR_SUCCESS;
		DWORD dpiError = ERROR_SUCCESS;
	};

	struct LockWindowTarget {
		HWND window = nullptr;
		DWORD processId = 0;
		RECT monitorRect{};
	};

	struct LockWindowObservation {
		std::optional<LockWindowTarget> target;
		DWORD error = ERROR_SUCCESS;
	};

	// Coordinates are physical pixels. Compare all four edges, including on negative-coordinate monitors.
	bool CoversMonitor(const RECT& window, const RECT& monitor, int tolerance = 8) noexcept;
	WindowMatchReason EvaluateLockWindow(const WindowDiagnostic& window) noexcept;
	WindowScanResult ScanTopLevelWindows();
	// Lightweight polling path: no executable paths, class names or diagnostic report allocations.
	LockWindowObservation FindLockWindow();
	std::wstring FormatWindowDiagnostics(const WindowScanResult& scan);

}
