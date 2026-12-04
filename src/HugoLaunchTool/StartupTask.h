#pragma once

#include "LaunchOperations.h"

namespace HugoLaunchTool {

	enum class StartupState { Missing, Disabled, Enabled, Outdated };
	enum class StartupChange { Enable, Disable, Remove, Install };

	struct StartupStatus {
		StartupState state = StartupState::Missing;
		std::optional<OperationError> error;
		bool legacyRun = false;
	};

	StartupStatus QueryStartupTask();
	std::optional<OperationError> RequestStartupChange(StartupChange change, HWND owner);
	std::optional<DWORD> RunStartupTaskCommand(std::wstring& arguments);

}
