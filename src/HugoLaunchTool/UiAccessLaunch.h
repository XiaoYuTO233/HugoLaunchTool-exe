#pragma once
#include <windows.h>
#include <string>

namespace HugoLaunchTool {
	struct UiAccessTokenStatus { bool enabled = false; DWORD error = ERROR_SUCCESS; };
	UiAccessTokenStatus QueryUiAccess(HANDLE process = GetCurrentProcess());
	std::wstring InstalledUiAccessPath();

	enum class UiAccessLaunchStatus { AlreadyEnabled, Relaunched, Failed };
	struct UiAccessLaunchResult {
		UiAccessLaunchStatus status = UiAccessLaunchStatus::Failed;
		DWORD error = ERROR_SUCCESS;
		std::wstring details;
	};
	UiAccessLaunchResult RequestInstalledUiAccess(HWND owner, const std::wstring& panelArgument);

	// Validate and consume the private parent-wait argument before creating any window or taking operation locks.
	DWORD PrepareUiAccessHandoff(std::wstring& arguments);
}
