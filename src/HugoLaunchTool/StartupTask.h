#pragma once

#include "LaunchOperations.h"

namespace HugoLaunchTool {

	enum class StartupState { Missing, Disabled, Enabled, Outdated };
	enum class StartupChange { Enable, Disable, Remove };

	struct StartupStatus {
		StartupState state = StartupState::Missing;
		std::optional<OperationError> error;
	};

	StartupStatus QueryStartupTask();
	std::optional<OperationError> RequestStartupChange(StartupChange change, HWND owner);
	std::optional<DWORD> RunStartupTaskCommand(std::wstring_view arguments);

}
