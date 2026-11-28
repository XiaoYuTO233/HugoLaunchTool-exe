#pragma once

#include "LaunchOperations.h"

namespace HugoLaunchTool {

	struct OperationMessage {
		std::wstring summary;
		std::wstring details;
		bool failed = false;
	};

	std::wstring FormatOperationError(const OperationError& error);
	OperationMessage DescribeProcessResult(const ProcessResult& result, bool includeMissing = true);
	OperationMessage DescribeServiceStart(const ServiceStartResult& result);
	OperationMessage DescribeRestartResult(const RestartResult& result);
	std::wstring DescribeServiceState(DWORD state);

}
