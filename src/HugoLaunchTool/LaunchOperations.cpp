#include "WinUtils/WinUtils.h"
#include "LaunchOperations.h"

#include <shellapi.h>
#include <tlhelp32.h>
#include <winsvc.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <condition_variable>
#include <memory>
#include <mutex>
#include <thread>
#include <type_traits>
#include <utility>

namespace HugoLaunchTool {
	namespace {
		using namespace std::chrono_literals;

		constexpr wchar_t kServiceName[] = L"SeewoCoreService";
		constexpr std::array<std::wstring_view, 4> kProcessesToTerminate = {
			L"SeewoServiceAssistant.exe",
			L"SeewoCore.exe",
			L"SeewoAbility.exe",
			L"SeewoLauncherGuard.exe"
		};
		constexpr auto kServiceStartTimeout = 30s;
		constexpr auto kServicePollInterval = 250ms;
		constexpr auto kMonitorInterval = 1s;
		constexpr wchar_t kStartupKey[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
		constexpr wchar_t kStartupName[] = L"HugoLaunchTool";

		using KernelHandle = std::unique_ptr<void, decltype(&CloseHandle)>;
		using ServiceHandle = std::unique_ptr<std::remove_pointer_t<SC_HANDLE>, decltype(&CloseServiceHandle)>;

		std::wstring StartupCommand() {
			const auto executable = WinUtils::GetCurrentProcessPath();
			if (executable.empty()) return {};
			return L"\"" + executable + L"\" --gui";
		}

		std::optional<OperationError> RequestProcessTermination(DWORD pid) {
			const KernelHandle process(OpenProcess(PROCESS_TERMINATE, FALSE, pid), CloseHandle);
			if (!process) {
				return OperationError{ OperationStage::OpenTargetProcess, GetLastError() };
			}
			if (!TerminateProcess(process.get(), 0)) {
				return OperationError{ OperationStage::TerminateTargetProcess, GetLastError() };
			}
			return std::nullopt;
		}

		std::optional<OperationError> ReadServiceStatus(SC_HANDLE service, SERVICE_STATUS_PROCESS& status) {
			DWORD bytesNeeded = 0;
			if (!QueryServiceStatusEx(service, SC_STATUS_PROCESS_INFO,
				reinterpret_cast<BYTE*>(&status), sizeof(status), &bytesNeeded)) {
				return OperationError{ OperationStage::QueryServiceStatus, GetLastError() };
			}
			return std::nullopt;
		}
	}

	OperationLock::OperationLock() noexcept {
		const HANDLE mutex = CreateMutexExW(nullptr, L"Global\\HugoLaunchTool.SeewoOperations", 0,
			SYNCHRONIZE | MUTEX_MODIFY_STATE);
		if (!mutex) {
			error_ = OperationError{ OperationStage::AcquireOperationLock, GetLastError() };
			return;
		}
		const DWORD result = WaitForSingleObject(mutex, 0);
		if (result == WAIT_OBJECT_0 || result == WAIT_ABANDONED) {
			mutex_ = mutex;
			return;
		}
		error_ = OperationError{ OperationStage::AcquireOperationLock,
			result == WAIT_TIMEOUT ? ERROR_BUSY : GetLastError() };
		CloseHandle(mutex);
	}

	OperationLock::~OperationLock() {
		if (!mutex_) return;
		ReleaseMutex(mutex_);
		CloseHandle(mutex_);
	}

	bool ProcessResult::Succeeded() const {
		return !scanError && std::ranges::none_of(processes, [](const ProcessOutcome& process) {
			return process.error.has_value();
		});
	}

	DWORD RemoveLegacyLogFile() {
		const auto path = WinUtils::GetCurrentProcessDir() + L"HugoLaunchTool.log";
		if (DeleteFileW(path.c_str())) return ERROR_SUCCESS;
		const auto error = GetLastError();
		return error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND ? ERROR_SUCCESS : error;
	}

	ProcessResult StopSeewoProcesses() {
		ProcessResult result;
		const HANDLE rawSnapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
		if (rawSnapshot == INVALID_HANDLE_VALUE) {
			result.scanError = OperationError{ OperationStage::SnapshotProcesses, GetLastError() };
			return result;
		}
		const KernelHandle snapshot(rawSnapshot, CloseHandle);
		const DWORD ownPid = GetCurrentProcessId();
		std::array<bool, kProcessesToTerminate.size()> found{};
		PROCESSENTRY32W entry{};
		entry.dwSize = sizeof(entry);
		for (BOOL hasEntry = Process32FirstW(snapshot.get(), &entry); hasEntry;
			hasEntry = Process32NextW(snapshot.get(), &entry)) {
			if (entry.th32ProcessID == ownPid) continue;
			const auto name = std::ranges::find(kProcessesToTerminate, std::wstring_view(entry.szExeFile));
			if (name == kProcessesToTerminate.end()) continue;

			found[name - kProcessesToTerminate.begin()] = true;
			result.processes.push_back({ *name, entry.th32ProcessID, RequestProcessTermination(entry.th32ProcessID) });
		}
		const DWORD scanStatus = GetLastError();
		if (scanStatus != ERROR_NO_MORE_FILES) {
			result.scanError = OperationError{ OperationStage::EnumerateProcesses, scanStatus };
			return result;
		}
		for (std::size_t i = 0; i < kProcessesToTerminate.size(); ++i) {
			if (!found[i]) result.notFound.push_back(kProcessesToTerminate[i]);
		}
		return result;
	}

	ServiceStartResult StartSeewoService() {
		const ServiceHandle manager(OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT), CloseServiceHandle);
		if (!manager) {
			return { ServiceStartStatus::Failed, OperationError{ OperationStage::OpenServiceManager, GetLastError() } };
		}
		const ServiceHandle service(OpenServiceW(manager.get(), kServiceName, SERVICE_START | SERVICE_QUERY_STATUS),
			CloseServiceHandle);
		if (!service) {
			return { ServiceStartStatus::Failed, OperationError{ OperationStage::OpenTargetService, GetLastError() } };
		}

		auto successStatus = ServiceStartStatus::Started;
		if (!StartServiceW(service.get(), 0, nullptr)) {
			const DWORD error = GetLastError();
			if (error != ERROR_SERVICE_ALREADY_RUNNING) {
				return { ServiceStartStatus::Failed, OperationError{ OperationStage::SubmitServiceStart, error } };
			}
			successStatus = ServiceStartStatus::AlreadyRunning;
		}

		const auto deadline = std::chrono::steady_clock::now() + kServiceStartTimeout;
		SERVICE_STATUS_PROCESS status{};
		for (;;) {
			if (const auto error = ReadServiceStatus(service.get(), status)) {
				return { ServiceStartStatus::Failed, error };
			}
			if (status.dwCurrentState == SERVICE_RUNNING) {
				return { successStatus, std::nullopt, status.dwCurrentState };
			}
			if (status.dwCurrentState == SERVICE_STOPPED) {
				const DWORD error = status.dwWin32ExitCode == ERROR_SUCCESS
					? ERROR_SERVICE_NOT_ACTIVE : status.dwWin32ExitCode;
				return { ServiceStartStatus::Failed, OperationError{ OperationStage::WaitForService, error }, status.dwCurrentState };
			}
			const auto now = std::chrono::steady_clock::now();
			if (now >= deadline) {
				return { ServiceStartStatus::Failed, OperationError{ OperationStage::WaitForService, ERROR_TIMEOUT }, status.dwCurrentState };
			}
			std::this_thread::sleep_until((std::min)(now + kServicePollInterval, deadline));
		}
	}

	ServiceStatusResult QuerySeewoServiceStatus() {
		const ServiceHandle manager(OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT), CloseServiceHandle);
		if (!manager) {
			return { 0, OperationError{ OperationStage::OpenServiceManager, GetLastError() } };
		}
		const ServiceHandle service(OpenServiceW(manager.get(), kServiceName, SERVICE_QUERY_STATUS), CloseServiceHandle);
		if (!service) {
			return { 0, OperationError{ OperationStage::OpenTargetService, GetLastError() } };
		}
		SERVICE_STATUS_PROCESS status{};
		if (const auto error = ReadServiceStatus(service.get(), status)) {
			return { 0, error };
		}
		return { status.dwCurrentState, std::nullopt };
	}

	RestartResult RestartSeewo() {
		auto processes = StopSeewoProcesses();
		std::this_thread::sleep_for(500ms);
		return { std::move(processes), StartSeewoService() };
	}

	ElevationResult RequestAdministrator(const std::wstring& arguments, HWND owner) {
		if (WinUtils::IsCurrentProcessAdmin()) {
			return { ElevationStatus::AlreadyElevated, std::nullopt };
		}
		const auto program = WinUtils::GetCurrentProcessPath();
		if (program.empty()) {
			return { ElevationStatus::Failed, OperationError{ OperationStage::RequestElevation, ERROR_BAD_PATHNAME } };
		}
		SHELLEXECUTEINFOW request{};
		request.cbSize = sizeof(request);
		request.fMask = SEE_MASK_NOASYNC | SEE_MASK_FLAG_NO_UI;
		request.hwnd = owner;
		request.lpVerb = L"runas";
		request.lpFile = program.c_str();
		request.lpParameters = arguments.c_str();
		request.nShow = SW_SHOWNORMAL;
		if (!ShellExecuteExW(&request)) {
			return { ElevationStatus::Failed, OperationError{ OperationStage::RequestElevation, GetLastError() } };
		}
		return { ElevationStatus::Relaunched, std::nullopt };
	}

	StartupStatus QueryStartupRegistration() {
		wchar_t command[MAX_PATH + 1]{};
		DWORD size = sizeof(command);
		const LSTATUS result = RegGetValueW(HKEY_CURRENT_USER, kStartupKey, kStartupName,
			RRF_RT_REG_SZ, nullptr, command, &size);
		if (result == ERROR_FILE_NOT_FOUND || result == ERROR_PATH_NOT_FOUND) return { StartupState::Disabled, std::nullopt };
		if (result == ERROR_MORE_DATA || result == ERROR_UNSUPPORTED_TYPE) return { StartupState::DifferentPath, std::nullopt };
		if (result != ERROR_SUCCESS) {
			return { StartupState::Disabled, OperationError{ OperationStage::ReadStartupRegistration, static_cast<DWORD>(result) } };
		}
		const auto expected = StartupCommand();
		const bool matches = !expected.empty() && CompareStringOrdinal(command, -1, expected.c_str(), -1, TRUE) == CSTR_EQUAL;
		return { matches ? StartupState::Enabled : StartupState::DifferentPath, std::nullopt };
	}

	std::optional<OperationError> SetStartupRegistration(bool enabled) {
		LSTATUS result = ERROR_SUCCESS;
		if (enabled) {
			const auto command = StartupCommand();
			if (command.empty() || command.size() > MAX_PATH) {
				return OperationError{ OperationStage::WriteStartupRegistration, ERROR_FILENAME_EXCED_RANGE };
			}
			HKEY key = nullptr;
			result = RegCreateKeyExW(HKEY_CURRENT_USER, kStartupKey, 0, nullptr, 0, KEY_SET_VALUE, nullptr, &key, nullptr);
			if (result == ERROR_SUCCESS) {
				const auto size = static_cast<DWORD>((command.size() + 1) * sizeof(wchar_t));
				result = RegSetValueExW(key, kStartupName, 0, REG_SZ, reinterpret_cast<const BYTE*>(command.c_str()), size);
				RegCloseKey(key);
			}
		}
		else {
			result = RegDeleteKeyValueW(HKEY_CURRENT_USER, kStartupKey, kStartupName);
			if (result == ERROR_FILE_NOT_FOUND || result == ERROR_PATH_NOT_FOUND) return std::nullopt;
		}
		if (result == ERROR_SUCCESS) return std::nullopt;
		return OperationError{ OperationStage::WriteStartupRegistration, static_cast<DWORD>(result) };
	}

	void MonitorSeewoProcesses(std::stop_token stopToken,
		const std::function<void(const ProcessResult&)>& onScan) {
		std::condition_variable_any wake;
		std::mutex waitMutex;
		while (!stopToken.stop_requested()) {
			onScan(StopSeewoProcesses());
			std::unique_lock lock(waitMutex);
			wake.wait_for(lock, stopToken, kMonitorInterval, [] { return false; });
		}
	}

}
