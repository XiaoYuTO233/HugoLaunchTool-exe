#include "StartupTask.h"

#include "UiAccessLaunch.h"

#include <sddl.h>
#include <shellapi.h>
#include <taskschd.h>
#include <wrl/client.h>

#include <array>
#include <memory>

namespace HugoLaunchTool {
	namespace {
		using Microsoft::WRL::ComPtr;
		constexpr wchar_t kTaskNamePrefix[] = L"HugoLaunchTool-";
		constexpr wchar_t kTrayArguments[] = L"--gui-tray";
		constexpr wchar_t kLaunchLoginPanel[] = L"--start-login-panel";
		constexpr wchar_t kVerifiedTrayArguments[] = L"--login-panel-tray";
		constexpr wchar_t kUnlimited[] = L"PT0S";
		constexpr std::wstring_view kCommandPrefix = L"--startup-task=";
		constexpr wchar_t kRunKey[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
		constexpr wchar_t kRunValue[] = L"HugoLaunchTool";

		struct SchedulerError { DWORD code; };

		void Check(HRESULT result) {
			if (SUCCEEDED(result)) return;
			throw SchedulerError{ HRESULT_FACILITY(result) == FACILITY_WIN32
				? static_cast<DWORD>(HRESULT_CODE(result)) : static_cast<DWORD>(result) };
		}

		class Apartment {
		public:
			Apartment() { Check(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE)); }
			~Apartment() { CoUninitialize(); }
			Apartment(const Apartment&) = delete;
			Apartment& operator=(const Apartment&) = delete;
		};

		class Bstr {
		public:
			Bstr() = default;
			explicit Bstr(std::wstring_view text)
				: value_(SysAllocStringLen(text.data(), static_cast<UINT>(text.size()))) {
				if (!value_) throw SchedulerError{ ERROR_OUTOFMEMORY };
			}
			~Bstr() { SysFreeString(value_); }
			Bstr(const Bstr&) = delete;
			Bstr& operator=(const Bstr&) = delete;
			BSTR get() const { return value_; }
			BSTR* receive() { return &value_; }
			std::wstring_view view() const { return { value_ ? value_ : L"", SysStringLen(value_) }; }
			VARIANT variant() const {
				VARIANT value{};
				value.vt = VT_BSTR;
				value.bstrVal = value_;
				return value;
			}

		private:
			BSTR value_ = nullptr;
		};

		bool Equal(std::wstring_view left, std::wstring_view right) {
			return left.size() == right.size() &&
				(left.empty() || CompareStringOrdinal(left.data(), static_cast<int>(left.size()),
					right.data(), static_cast<int>(right.size()), TRUE) == CSTR_EQUAL);
		}

		std::wstring ReadProgramFiles(const wchar_t* name) {
			constexpr wchar_t key[] = L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion";
			constexpr DWORD flags = RRF_RT_REG_SZ | RRF_SUBKEY_WOW6464KEY;
			DWORD size = 0;
			if (RegGetValueW(HKEY_LOCAL_MACHINE, key, name, flags, nullptr, nullptr, &size) != ERROR_SUCCESS || !size) return {};
			std::wstring path(size / sizeof(wchar_t), L'\0');
			if (RegGetValueW(HKEY_LOCAL_MACHINE, key, name, flags, nullptr, path.data(), &size) != ERROR_SUCCESS) return {};
			path.resize(size / sizeof(wchar_t) - 1);
			return path;
		}

		struct InstalledProgram {
			std::wstring panel;
			std::wstring launcher;
			std::wstring directory;
			DWORD error = ERROR_FILE_NOT_FOUND;
		};

		DWORD CheckPath(const std::wstring& path, bool directory) {
			const DWORD attributes = GetFileAttributesW(path.c_str());
			if (attributes == INVALID_FILE_ATTRIBUTES) return GetLastError();
			if ((attributes & FILE_ATTRIBUTE_REPARSE_POINT) || ((attributes & FILE_ATTRIBUTE_DIRECTORY) != 0) != directory) {
				return ERROR_BAD_PATHNAME;
			}
			return ERROR_SUCCESS;
		}

		DWORD CheckManifest(const std::wstring& path, bool uiAccess) {
			ACTCTXW source{};
			source.cbSize = sizeof(source);
			source.dwFlags = ACTCTX_FLAG_RESOURCE_NAME_VALID;
			source.lpSource = path.c_str();
			source.lpResourceName = MAKEINTRESOURCEW(1);
			const HANDLE context = CreateActCtxW(&source);
			if (context == INVALID_HANDLE_VALUE) return GetLastError();
			ACTIVATION_CONTEXT_RUN_LEVEL_INFORMATION level{};
			const BOOL read = QueryActCtxW(0, context, nullptr, RunlevelInformationInActivationContext,
				&level, sizeof(level), nullptr);
			const DWORD error = read ? ERROR_SUCCESS : GetLastError();
			ReleaseActCtx(context);
			if (error) return error;
			return (level.UiAccess != 0) == uiAccess && level.RunLevel == ACTCTX_RUN_LEVEL_AS_INVOKER
				? ERROR_SUCCESS : ERROR_INVALID_DATA;
		}

		InstalledProgram FindInstalledProgram(std::wstring_view existingLauncher = {}) {
			InstalledProgram firstFailure;
			for (const wchar_t* rootName : { L"ProgramFilesDir", L"ProgramFilesDir (x86)" }) {
				auto root = ReadProgramFiles(rootName);
				if (root.size() < 3 || root[1] != L':' || root[2] != L'\\') continue;
				if (root.back() == L'\\') root.pop_back();
				const std::wstring directory = root + L"\\HugoLaunchTool";
				const std::wstring panel = directory + L"\\HugoLaunchTool.exe";
				const std::wstring launcher = directory + L"\\HugoLaunchTool-Login.exe";
				if (!existingLauncher.empty() && !Equal(existingLauncher, launcher)) continue;
				DWORD error = CheckPath(root, true);
				if (!error) error = CheckPath(directory, true);
				if (!error) error = CheckPath(panel, false);
				if (!error) error = CheckPath(launcher, false);
				if (!error) error = VerifyExecutableSignature(panel);
				if (!error) error = VerifyExecutableSignature(launcher);
				if (!error) error = CheckManifest(panel, true);
				if (!error) error = CheckManifest(launcher, false);
				if (!error) return { panel, launcher, directory, ERROR_SUCCESS };
				if (error != ERROR_PATH_NOT_FOUND && error != ERROR_FILE_NOT_FOUND) firstFailure.error = error;
			}
			return firstFailure;
		}

		bool IdentifiesUser(std::wstring_view stored, const std::wstring& expected) {
			if (Equal(stored, expected)) return true;
			if (stored.empty()) return false;
			DWORD sidSize = 0, domainSize = 0;
			SID_NAME_USE use{};
			LookupAccountNameW(nullptr, stored.data(), nullptr, &sidSize, nullptr, &domainSize, &use);
			if (!sidSize) return false;
			std::vector<BYTE> sid(sidSize);
			std::wstring domain(domainSize, L'\0');
			if (!LookupAccountNameW(nullptr, stored.data(), sid.data(), &sidSize, domain.data(), &domainSize, &use)) return false;
			LPWSTR text = nullptr;
			if (!ConvertSidToStringSidW(sid.data(), &text)) return false;
			const std::unique_ptr<wchar_t, decltype(&LocalFree)> freeText(text, LocalFree);
			return Equal(text, expected);
		}

		ComPtr<ITaskService> ConnectScheduler() {
			ComPtr<ITaskService> service;
			Check(CoCreateInstance(CLSID_TaskScheduler, nullptr, CLSCTX_INPROC_SERVER,
				IID_PPV_ARGS(service.GetAddressOf())));
			const VARIANT empty{};
			Check(service->Connect(empty, empty, empty, empty));
			return service;
		}

		ComPtr<ITaskFolder> RootFolder(ITaskService& service) {
			ComPtr<ITaskFolder> root;
			Check(service.GetFolder(Bstr(L"\\").get(), root.GetAddressOf()));
			return root;
		}

		bool IsMissingTask(HRESULT result) {
			return result == HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND) || result == HRESULT_FROM_WIN32(ERROR_PATH_NOT_FOUND);
		}

		ComPtr<IRegisteredTask> FindTask(ITaskFolder& root, const Bstr& name) {
			ComPtr<IRegisteredTask> task;
			const HRESULT result = root.GetTask(name.get(), task.GetAddressOf());
			if (!IsMissingTask(result)) Check(result);
			return task;
		}

		bool MatchesPrincipal(ITaskDefinition& definition, const std::wstring& sid) {
			ComPtr<IPrincipal> principal;
			Check(definition.get_Principal(principal.GetAddressOf()));
			TASK_LOGON_TYPE logon{};
			TASK_RUNLEVEL_TYPE runLevel{};
			Bstr user;
			Check(principal->get_UserId(user.receive()));
			Check(principal->get_LogonType(&logon));
			Check(principal->get_RunLevel(&runLevel));
			return IdentifiesUser(user.view(), sid) && logon == TASK_LOGON_INTERACTIVE_TOKEN && runLevel == TASK_RUNLEVEL_HIGHEST;
		}

		bool MatchesTrigger(ITaskDefinition& definition, const std::wstring& sid) {
			ComPtr<ITriggerCollection> triggers;
			Check(definition.get_Triggers(triggers.GetAddressOf()));
			LONG count = 0;
			Check(triggers->get_Count(&count));
			if (count != 1) return false;
			ComPtr<ITrigger> trigger;
			Check(triggers->get_Item(1, trigger.GetAddressOf()));
			TASK_TRIGGER_TYPE2 type{};
			VARIANT_BOOL enabled = VARIANT_FALSE;
			Check(trigger->get_Type(&type));
			Check(trigger->get_Enabled(&enabled));
			if (type != TASK_TRIGGER_LOGON || enabled != VARIANT_TRUE) return false;
			ComPtr<ILogonTrigger> logon;
			Check(trigger.As(&logon));
			Bstr user, delay, start, end;
			Check(logon->get_UserId(user.receive()));
			Check(logon->get_Delay(delay.receive()));
			Check(logon->get_StartBoundary(start.receive()));
			Check(logon->get_EndBoundary(end.receive()));
			return IdentifiesUser(user.view(), sid) && (delay.view().empty() || delay.view() == kUnlimited) &&
				start.view().empty() && end.view().empty();
		}

		InstalledProgram ReadInstalledAction(ITaskDefinition& definition) {
			ComPtr<IActionCollection> actions;
			Check(definition.get_Actions(actions.GetAddressOf()));
			LONG count = 0;
			Check(actions->get_Count(&count));
			if (count != 1) return {};
			ComPtr<IAction> action;
			Check(actions->get_Item(1, action.GetAddressOf()));
			TASK_ACTION_TYPE type{};
			Check(action->get_Type(&type));
			if (type != TASK_ACTION_EXEC) return {};
			ComPtr<IExecAction> exec;
			Check(action.As(&exec));
			Bstr path, arguments, directory;
			Check(exec->get_Path(path.receive()));
			Check(exec->get_Arguments(arguments.receive()));
			Check(exec->get_WorkingDirectory(directory.receive()));
			if (path.view().empty() || arguments.view() != kLaunchLoginPanel) return {};
			auto installed = FindInstalledProgram(path.view());
			if (installed.error || !Equal(directory.view(), installed.directory)) return {};
			return installed;
		}

		bool MatchesSettings(ITaskDefinition& definition) {
			ComPtr<ITaskSettings> settings;
			Check(definition.get_Settings(settings.GetAddressOf()));
			Bstr timeLimit;
			TASK_INSTANCES_POLICY instances{};
			VARIANT_BOOL blockBattery = VARIANT_TRUE, stopBattery = VARIANT_TRUE,
				requireIdle = VARIANT_TRUE, requireNetwork = VARIANT_TRUE;
			Check(settings->get_ExecutionTimeLimit(timeLimit.receive()));
			Check(settings->get_MultipleInstances(&instances));
			Check(settings->get_DisallowStartIfOnBatteries(&blockBattery));
			Check(settings->get_StopIfGoingOnBatteries(&stopBattery));
			Check(settings->get_RunOnlyIfIdle(&requireIdle));
			Check(settings->get_RunOnlyIfNetworkAvailable(&requireNetwork));
			return timeLimit.view() == kUnlimited && instances == TASK_INSTANCES_IGNORE_NEW &&
				blockBattery == VARIANT_FALSE && stopBattery == VARIANT_FALSE &&
				requireIdle == VARIANT_FALSE && requireNetwork == VARIANT_FALSE;
		}

		bool TaskEnabled(IRegisteredTask& task) {
			VARIANT_BOOL enabled = VARIANT_FALSE;
			Check(task.get_Enabled(&enabled));
			return enabled == VARIANT_TRUE;
		}

		InstalledProgram ReadConfiguredProgram(IRegisteredTask& task, const std::wstring& sid) {
			ComPtr<ITaskDefinition> definition;
			Check(task.get_Definition(definition.GetAddressOf()));
			if (!MatchesPrincipal(*definition.Get(), sid) || !MatchesTrigger(*definition.Get(), sid) ||
				!MatchesSettings(*definition.Get())) return {};
			return ReadInstalledAction(*definition.Get());
		}

		StartupState ReadTask(ITaskFolder& root, const Bstr& name, const std::wstring& sid) {
			const auto task = FindTask(root, name);
			if (!task) return StartupState::Missing;
			if (!TaskEnabled(*task.Get())) return StartupState::Disabled;
			return ReadConfiguredProgram(*task.Get(), sid).error ? StartupState::Outdated : StartupState::Enabled;
		}

		bool HasLegacyRun() {
			DWORD size = 0;
			const auto error = RegGetValueW(HKEY_CURRENT_USER, kRunKey, kRunValue, RRF_RT_ANY, nullptr, nullptr, &size);
			if (error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND) return false;
			if (error) throw SchedulerError{ static_cast<DWORD>(error) };
			return true;
		}

		void RemoveLegacyRun() {
			const auto error = RegDeleteKeyValueW(HKEY_CURRENT_USER, kRunKey, kRunValue);
			if (error && error != ERROR_FILE_NOT_FOUND && error != ERROR_PATH_NOT_FOUND) {
				throw SchedulerError{ static_cast<DWORD>(error) };
			}
		}

		void RegisterTask(ITaskService& service, ITaskFolder& root, const Bstr& name, const std::wstring& sid,
			const InstalledProgram& installed, bool enabled) {
			const Bstr user(sid);
			ComPtr<ITaskDefinition> definition;
			Check(service.NewTask(0, definition.GetAddressOf()));
			ComPtr<IPrincipal> principal;
			Check(definition->get_Principal(principal.GetAddressOf()));
			Check(principal->put_UserId(user.get()));
			Check(principal->put_LogonType(TASK_LOGON_INTERACTIVE_TOKEN));
			Check(principal->put_RunLevel(TASK_RUNLEVEL_HIGHEST));

			ComPtr<ITriggerCollection> triggers;
			Check(definition->get_Triggers(triggers.GetAddressOf()));
			ComPtr<ITrigger> trigger;
			Check(triggers->Create(TASK_TRIGGER_LOGON, trigger.GetAddressOf()));
			ComPtr<ILogonTrigger> logon;
			Check(trigger.As(&logon));
			Check(logon->put_UserId(user.get()));
			Check(logon->put_Enabled(VARIANT_TRUE));

			ComPtr<IActionCollection> actions;
			Check(definition->get_Actions(actions.GetAddressOf()));
			ComPtr<IAction> action;
			Check(actions->Create(TASK_ACTION_EXEC, action.GetAddressOf()));
			ComPtr<IExecAction> exec;
			Check(action.As(&exec));
			Check(exec->put_Path(Bstr(installed.launcher).get()));
			Check(exec->put_Arguments(Bstr(kLaunchLoginPanel).get()));
			Check(exec->put_WorkingDirectory(Bstr(installed.directory).get()));

			ComPtr<ITaskSettings> settings;
			Check(definition->get_Settings(settings.GetAddressOf()));
			Check(settings->put_Enabled(enabled ? VARIANT_TRUE : VARIANT_FALSE));
			Check(settings->put_ExecutionTimeLimit(Bstr(kUnlimited).get()));
			Check(settings->put_MultipleInstances(TASK_INSTANCES_IGNORE_NEW));
			Check(settings->put_DisallowStartIfOnBatteries(VARIANT_FALSE));
			Check(settings->put_StopIfGoingOnBatteries(VARIANT_FALSE));
			Check(settings->put_RunOnlyIfIdle(VARIANT_FALSE));
			Check(settings->put_RunOnlyIfNetworkAvailable(VARIANT_FALSE));

			// The elevated service and administrators write this task. The target user's filtered token reads it.
			const Bstr security(L"O:BAD:P(A;;GA;;;SY)(A;;GA;;;BA)(A;;GR;;;" + sid + L")");
			const VARIANT empty{};
			ComPtr<IRegisteredTask> registered;
			Check(root.RegisterTaskDefinition(name.get(), definition.Get(), TASK_CREATE_OR_UPDATE | TASK_DONT_ADD_PRINCIPAL_ACE,
				user.variant(), empty, TASK_LOGON_INTERACTIVE_TOKEN, security.variant(), registered.GetAddressOf()));
		}

		std::wstring CurrentExecutable();

		void ConfigureTask(ITaskService& scheduler, ITaskFolder& root, const Bstr& name,
			const std::wstring& sid, StartupChange change) {
			const bool installing = change == StartupChange::Install;
			const auto installed = installing ? FindInstalledProgram(CurrentExecutable()) : FindInstalledProgram();
			if (installed.error) throw SchedulerError{ installed.error };
			const auto previous = FindTask(root, name);
			const bool wasEnabled = previous && TaskEnabled(*previous.Get());
			const auto previousProgram = previous ? ReadConfiguredProgram(*previous.Get(), sid) : InstalledProgram{};
			const bool enable = !installing || !previous || wasEnabled;
			const bool migrate = HasLegacyRun();

			RegisterTask(scheduler, root, name, sid, installed, enable);
			try {
				const auto verified = FindTask(root, name);
				if (!verified || TaskEnabled(*verified.Get()) != enable ||
					!Equal(ReadConfiguredProgram(*verified.Get(), sid).launcher, installed.launcher)) {
					throw SchedulerError{ ERROR_INVALID_DATA };
				}
				if (migrate) RemoveLegacyRun();
			}
			catch (...) {
				// Recreate only a previously verified application task, never arbitrary saved task actions.
				if (!previousProgram.error) RegisterTask(scheduler, root, name, sid, previousProgram, wasEnabled);
				else if (!previous) {
					const auto error = root.DeleteTask(name.get(), 0);
					if (!IsMissingTask(error)) Check(error);
				}
				else if (const auto current = FindTask(root, name)) Check(current->put_Enabled(VARIANT_FALSE));
				throw;
			}
		}

		void DisableTask(ITaskFolder& root, const Bstr& name) {
			const auto task = FindTask(root, name);
			const bool wasEnabled = task && TaskEnabled(*task.Get());
			if (wasEnabled) Check(task->put_Enabled(VARIANT_FALSE));
			try {
				if (const auto current = FindTask(root, name); current && TaskEnabled(*current.Get())) {
					throw SchedulerError{ ERROR_INVALID_DATA };
				}
				RemoveLegacyRun();
			}
			catch (...) {
				if (wasEnabled) Check(task->put_Enabled(VARIANT_TRUE));
				throw;
			}
		}

		void ChangeTask(StartupChange change, std::wstring_view expectedUser) {
			const auto user = ProcessUserSid();
			if (user.empty() || !Equal(user, expectedUser)) throw SchedulerError{ ERROR_INVALID_OWNER };
			if (!IsProcessElevated()) throw SchedulerError{ ERROR_ELEVATION_REQUIRED };
			const auto mutexName = L"Global\\HugoLaunchTool.LoginTask." + user;
			const HandoffEvent mutex(CreateMutexExW(nullptr, mutexName.c_str(), 0, SYNCHRONIZE | MUTEX_MODIFY_STATE), CloseHandle);
			if (!mutex) throw SchedulerError{ GetLastError() };
			const auto wait = WaitForSingleObject(mutex.get(), 10000);
			if (wait != WAIT_OBJECT_0 && wait != WAIT_ABANDONED) {
				throw SchedulerError{ wait == WAIT_TIMEOUT ? ERROR_TIMEOUT : GetLastError() };
			}
			struct Unlock {
				HANDLE mutex;
				~Unlock() { ReleaseMutex(mutex); }
			} unlock{ mutex.get() };
			const Apartment apartment;
			const auto scheduler = ConnectScheduler();
			const auto root = RootFolder(*scheduler.Get());
			const Bstr name(kTaskNamePrefix + user);
			switch (change) {
			case StartupChange::Enable:
			case StartupChange::Install:
				ConfigureTask(*scheduler.Get(), *root.Get(), name, user, change);
				break;
			case StartupChange::Disable:
				DisableTask(*root.Get(), name);
				break;
			case StartupChange::Remove:
				DisableTask(*root.Get(), name);
				const HRESULT result = root->DeleteTask(name.get(), 0);
				if (!IsMissingTask(result)) Check(result);
				break;
			}
		}

		std::wstring_view ChangeName(StartupChange change) {
			switch (change) {
			case StartupChange::Enable: return L"enable";
			case StartupChange::Disable: return L"disable";
			case StartupChange::Remove: return L"remove";
			case StartupChange::Install: return L"install";
			}
			return {};
		}

		std::wstring CurrentExecutable() {
			std::wstring program(32768, L'\0');
			const DWORD length = GetModuleFileNameW(nullptr, program.data(), static_cast<DWORD>(program.size()));
			if (!length) throw SchedulerError{ GetLastError() };
			if (length >= program.size()) throw SchedulerError{ ERROR_INSUFFICIENT_BUFFER };
			program.resize(length);
			return program;
		}

		HandoffEvent LaunchThroughShell(const std::wstring& program, const wchar_t* arguments, HWND owner) {
			SHELLEXECUTEINFOW launch{};
			launch.cbSize = sizeof(launch);
			launch.fMask = SEE_MASK_NOASYNC | SEE_MASK_NOCLOSEPROCESS | SEE_MASK_FLAG_NO_UI;
			launch.hwnd = owner;
			launch.lpVerb = L"runas";
			launch.lpFile = program.c_str();
			launch.lpParameters = arguments;
			launch.nShow = SW_HIDE;
			if (!ShellExecuteExW(&launch)) throw SchedulerError{ GetLastError() };
			if (!launch.hProcess) throw SchedulerError{ ERROR_INVALID_HANDLE };
			return { launch.hProcess, CloseHandle };
		}

		DWORD WaitForExit(HANDLE process, DWORD timeout) {
			const auto wait = WaitForSingleObject(process, timeout);
			if (wait != WAIT_OBJECT_0) return wait == WAIT_TIMEOUT ? ERROR_TIMEOUT : GetLastError();
			DWORD result = ERROR_SUCCESS;
			return GetExitCodeProcess(process, &result) ? result : GetLastError();
		}

		DWORD RunElevatedChange(StartupChange change, HWND owner, const std::wstring& user) {
			const Apartment apartment;
			std::wstring arguments(kCommandPrefix);
			arguments += ChangeName(change);
			arguments += L":";
			arguments += user;
			const auto process = LaunchThroughShell(CurrentExecutable(), arguments.c_str(), owner);
			return WaitForExit(process.get(), 30000);
		}

		DWORD LaunchLoginPanel() {
			if (!IsProcessElevated()) return ERROR_ELEVATION_REQUIRED;
			const auto installed = FindInstalledProgram(CurrentExecutable());
			if (installed.error) return installed.error;
			const Apartment apartment;
			// Task Scheduler starts this ordinary signed executable. Windows Shell starts and validates the UIAccess panel.
			const auto panel = LaunchThroughShell(installed.panel, kVerifiedTrayArguments, nullptr);
			return WaitForExit(panel.get(), INFINITE);
		}
	}

	StartupStatus QueryStartupTask() {
		try {
			const auto user = ProcessUserSid();
			if (user.empty()) throw SchedulerError{ ERROR_INVALID_SID };
			const Apartment apartment;
			const auto scheduler = ConnectScheduler();
			const auto root = RootFolder(*scheduler.Get());
			return { ReadTask(*root.Get(), Bstr(kTaskNamePrefix + user), user), std::nullopt, HasLegacyRun() };
		}
		catch (const SchedulerError& error) {
			return { StartupState::Missing, OperationError{ OperationStage::ReadStartupRegistration, error.code } };
		}
	}

	std::optional<OperationError> RequestStartupChange(StartupChange change, HWND owner) {
		try {
			const auto user = ProcessUserSid();
			if (user.empty()) throw SchedulerError{ ERROR_INVALID_SID };
			if (IsProcessElevated()) ChangeTask(change, user);
			else if (const auto error = RunElevatedChange(change, owner, user)) throw SchedulerError{ error };
			return std::nullopt;
		}
		catch (const SchedulerError& error) {
			return OperationError{ OperationStage::WriteStartupRegistration, error.code };
		}
	}

	std::optional<DWORD> RunStartupTaskCommand(std::wstring& command) {
		if (command == kVerifiedTrayArguments) {
			const auto uiAccess = QueryUiAccess();
			if (!uiAccess.enabled) return uiAccess.error ? uiAccess.error : ERROR_PRIVILEGE_NOT_HELD;
			if (!IsProcessElevated()) return ERROR_ELEVATION_REQUIRED;
			command = kTrayArguments;
			return std::nullopt;
		}
		if (command == kLaunchLoginPanel) {
			try { return LaunchLoginPanel(); }
			catch (const SchedulerError& error) { return error.code; }
			catch (const std::bad_alloc&) { return ERROR_OUTOFMEMORY; }
		}
		std::wstring_view arguments = command;
		if (!arguments.starts_with(kCommandPrefix)) return std::nullopt;
		arguments.remove_prefix(kCommandPrefix.size());
		const auto separator = arguments.find(L':');
		if (separator == std::wstring_view::npos) return ERROR_INVALID_PARAMETER;
		const auto verb = arguments.substr(0, separator);
		constexpr std::array actions{ StartupChange::Enable, StartupChange::Disable, StartupChange::Remove, StartupChange::Install };
		for (const auto change : actions) {
			if (ChangeName(change) != verb) continue;
			try {
				ChangeTask(change, arguments.substr(separator + 1));
				return ERROR_SUCCESS;
			}
			catch (const SchedulerError& error) { return error.code; }
			catch (const std::bad_alloc&) { return ERROR_OUTOFMEMORY; }
		}
		return ERROR_INVALID_PARAMETER;
	}
}
