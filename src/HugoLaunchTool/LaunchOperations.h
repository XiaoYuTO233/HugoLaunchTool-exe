#pragma once

#include <Windows.h>

#include <functional>
#include <optional>
#include <stop_token>
#include <string>
#include <string_view>
#include <vector>

namespace HugoLaunchTool {

	enum class OperationStage {
		AcquireOperationLock,
		SnapshotProcesses,
		EnumerateProcesses,
		OpenTargetProcess,
		TerminateTargetProcess,
		OpenServiceManager,
		OpenTargetService,
		SubmitServiceStart,
		QueryServiceStatus,
		WaitForService,
		RequestElevation,
		ReadStartupRegistration,
		WriteStartupRegistration
	};

	struct OperationError {
		OperationStage stage;
		DWORD code;
	};

	// Acquire and release on the same thread. Hold until the operation's worker has joined.
	class OperationLock {
	public:
		OperationLock() noexcept;
		~OperationLock();
		OperationLock(const OperationLock&) = delete;
		OperationLock& operator=(const OperationLock&) = delete;
		const std::optional<OperationError>& Error() const noexcept { return error_; }

	private:
		HANDLE mutex_ = nullptr;
		std::optional<OperationError> error_;
	};

	struct ProcessOutcome {
		std::wstring_view name;
		DWORD pid;
		// An empty error means Windows accepted the termination request.
		std::optional<OperationError> error;
	};

	struct ProcessResult {
		std::vector<ProcessOutcome> processes;
		std::vector<std::wstring_view> notFound;
		std::optional<OperationError> scanError;
		bool Succeeded() const;
	};

	enum class ServiceStartStatus { Started, AlreadyRunning, Failed };

	struct ServiceStartResult {
		ServiceStartStatus status;
		std::optional<OperationError> error;
		DWORD serviceState = 0;
	};

	struct ServiceStatusResult {
		DWORD serviceState = 0;
		std::optional<OperationError> error;
	};

	struct RestartResult {
		ProcessResult processes;
		ServiceStartResult service;
	};

	enum class ElevationStatus { AlreadyElevated, Relaunched, Failed };

	struct ElevationResult {
		ElevationStatus status;
		std::optional<OperationError> error;
	};

	enum class StartupState { Disabled, Enabled, DifferentPath };

	struct StartupStatus {
		StartupState state;
		std::optional<OperationError> error;
	};

	ProcessResult StopSeewoProcesses();
	// Remove only this application's known legacy log; never create a replacement.
	DWORD RemoveLegacyLogFile();
	ServiceStartResult StartSeewoService();
	ServiceStatusResult QuerySeewoServiceStatus();
	RestartResult RestartSeewo();
	ElevationResult RequestAdministrator(const std::wstring& arguments, HWND owner = nullptr);
	StartupStatus QueryStartupRegistration();
	std::optional<OperationError> SetStartupRegistration(bool enabled);

	// Runs on the caller's worker thread and wakes promptly when stop is requested.
	void MonitorSeewoProcesses(std::stop_token stopToken,
		const std::function<void(const ProcessResult&)>& onScan);

}
