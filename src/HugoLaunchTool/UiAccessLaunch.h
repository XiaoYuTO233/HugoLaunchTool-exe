#pragma once
#include <windows.h>
#include <memory>
#include <string>

namespace HugoLaunchTool {
	using HandoffEvent = std::unique_ptr<void, decltype(&CloseHandle)>;
	struct UiAccessTokenStatus { bool enabled = false; DWORD error = ERROR_SUCCESS; };
	UiAccessTokenStatus QueryUiAccess(HANDLE process = GetCurrentProcess());
	bool IsProcessElevated(HANDLE process = GetCurrentProcess());
	std::wstring ProcessUserSid(HANDLE process = GetCurrentProcess());
	std::wstring InstalledUiAccessPath();
	DWORD VerifyExecutableSignature(const std::wstring& path);

	struct PanelHandoff {
		DWORD previousPid = 0;
		std::wstring eventName;
		bool requireUiAccess = false;
		bool requireAdministrator = false;
	};
	DWORD ParsePanelHandoff(std::wstring& arguments, PanelHandoff& handoff);
	DWORD WaitForPanelHandoff(const PanelHandoff& handoff);

	struct PanelHandoffResult {
		DWORD error = ERROR_SUCCESS;
		HandoffEvent release{ nullptr, CloseHandle };
	};
	PanelHandoffResult RequestElevatedPanel(HWND owner, const std::wstring& panelArgument);

	enum class UiAccessLaunchStatus { AlreadyEnabled, Relaunched, Failed };
	struct UiAccessLaunchResult {
		UiAccessLaunchStatus status = UiAccessLaunchStatus::Failed;
		DWORD error = ERROR_SUCCESS;
		std::wstring details;
		HandoffEvent release{ nullptr, CloseHandle };
	};
	UiAccessLaunchResult RequestInstalledUiAccess(HWND owner, const std::wstring& panelArgument);

	// Accept the earlier signed handoff format from older portable builds.
	DWORD PrepareUiAccessHandoff(std::wstring& arguments);
}
