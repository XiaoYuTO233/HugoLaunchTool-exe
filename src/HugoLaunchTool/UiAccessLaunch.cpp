#include "UiAccessLaunch.h"

#include <objbase.h>
#include <sddl.h>
#include <shlobj.h>
#include <shellapi.h>
#include <softpub.h>
#include <wintrust.h>

#include <array>
#include <cwctype>
#include <limits>
#include <memory>
#include <string_view>
#include <utility>
#include <vector>

namespace HugoLaunchTool {
	namespace {
		using Handle = std::unique_ptr<void, decltype(&CloseHandle)>;
		constexpr std::array<std::wstring_view, 7> kPanelArguments{
			L"--gui", L"--gui-uiaccess", L"--gui-tray", L"--gui-kill", L"--gui-monitor", L"--gui-start", L"--gui-restart"
		};
		constexpr std::wstring_view kHandoffArgument = L"--panel-handoff=";
		constexpr wchar_t kHandoffEventPrefix[] = L"Local\\HugoLaunchTool.Handoff.";
		bool IsPanelArgument(std::wstring_view value) {
			for (const auto allowed : kPanelArguments) if (value == allowed) return true;
			return false;
		}
		bool IsOperationArgument(std::wstring_view value) {
			return value == L"--gui-kill" || value == L"--gui-monitor" || value == L"--gui-start" || value == L"--gui-restart";
		}
		bool ParsePid(std::wstring_view digits, DWORD& pid) {
			if (digits.empty()) return false;
			for (const auto digit : digits) {
				if (digit < L'0' || digit > L'9' || pid > ((std::numeric_limits<DWORD>::max)() - (digit - L'0')) / 10) return false;
				pid = pid * 10 + (digit - L'0');
			}
			return pid != 0 && pid != GetCurrentProcessId();
		}
		bool IsGuid(std::wstring_view value) {
			if (value.size() != 38 || value.front() != L'{' || value.back() != L'}') return false;
			for (std::size_t i = 1; i < value.size() - 1; ++i) {
				if (i == 9 || i == 14 || i == 19 || i == 24) {
					if (value[i] != L'-') return false;
				}
				else if (!std::iswxdigit(static_cast<wint_t>(value[i]))) return false;
			}
			return true;
		}
		DWORD WaitError(DWORD result) {
			return result == WAIT_TIMEOUT ? ERROR_TIMEOUT : GetLastError();
		}
		PanelHandoffResult LaunchSuccessor(HWND owner, const std::wstring& executable,
			const std::wstring& panelArgument, bool requireUiAccess) {
			GUID id{};
			const auto createId = CoCreateGuid(&id);
			if (FAILED(createId)) return { static_cast<DWORD>(createId) };
			wchar_t guid[39]{};
			if (!StringFromGUID2(id, guid, 39)) return { ERROR_INVALID_DATA };
			const std::wstring eventName = std::wstring(kHandoffEventPrefix) + guid;

			// A different administrator chosen through UAC can open these one-time events.
			const auto sid = ProcessUserSid();
			if (sid.empty()) return { ERROR_INVALID_SID };
			const std::wstring access = L"D:P(A;;GA;;;SY)(A;;GA;;;BA)(A;;GA;;;" + sid + L")S:(ML;;NW;;;ME)";
			PSECURITY_DESCRIPTOR descriptor = nullptr;
			if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(
				access.c_str(), SDDL_REVISION_1, &descriptor, nullptr)) {
				return { GetLastError() };
			}
			const std::unique_ptr<void, decltype(&LocalFree)> freeDescriptor(descriptor, LocalFree);
			SECURITY_ATTRIBUTES security{ sizeof(security), descriptor, FALSE };
			const Handle ready(CreateEventW(&security, TRUE, FALSE, (eventName + L".Ready").c_str()), CloseHandle);
			if (!ready || GetLastError() == ERROR_ALREADY_EXISTS) return { GetLastError() };
			Handle release(CreateEventW(&security, TRUE, FALSE, (eventName + L".Release").c_str()), CloseHandle);
			if (!release || GetLastError() == ERROR_ALREADY_EXISTS) return { GetLastError() };

			const auto arguments = panelArgument + L" " + std::wstring(kHandoffArgument)
				+ (requireUiAccess ? L"ui:" : L"admin:") + std::to_wstring(GetCurrentProcessId()) + L":" + guid;
			SHELLEXECUTEINFOW request{};
			request.cbSize = sizeof(request);
			request.fMask = SEE_MASK_NOCLOSEPROCESS | SEE_MASK_NOASYNC | SEE_MASK_FLAG_NO_UI;
			request.hwnd = owner; request.lpVerb = L"runas"; request.lpFile = executable.c_str();
			request.lpParameters = arguments.c_str(); request.nShow = SW_SHOWNORMAL;
			if (!ShellExecuteExW(&request)) return { GetLastError() };
			const Handle child(request.hProcess, CloseHandle);
			if (!child) return { ERROR_INVALID_HANDLE };
			if ((requireUiAccess && !QueryUiAccess(child.get()).enabled) ||
				((!requireUiAccess || IsOperationArgument(panelArgument)) && !IsProcessElevated(child.get()))) {
				return { ERROR_PRIVILEGE_NOT_HELD };
			}

			const HANDLE events[] = { child.get(), ready.get() };
			const auto result = WaitForMultipleObjects(2, events, FALSE, 20000);
			if (result == WAIT_OBJECT_0) {
				DWORD exitCode = 0;
				if (GetExitCodeProcess(child.get(), &exitCode) && exitCode) return { exitCode };
				return { ERROR_PROCESS_ABORTED };
			}
			if (result != WAIT_OBJECT_0 + 1) return { WaitError(result) };
			return { ERROR_SUCCESS, std::move(release) };
		}
		LONG VerifyTrustedSignature(const std::wstring& path) {
			WINTRUST_FILE_INFO file{};
			file.cbStruct = sizeof(file); file.pcwszFilePath = path.c_str();
			WINTRUST_DATA trust{};
			trust.cbStruct = sizeof(trust); trust.dwUIChoice = WTD_UI_NONE;
			trust.fdwRevocationChecks = WTD_REVOKE_NONE; trust.dwUnionChoice = WTD_CHOICE_FILE;
			trust.pFile = &file; trust.dwStateAction = WTD_STATEACTION_VERIFY;
			trust.dwProvFlags = WTD_CACHE_ONLY_URL_RETRIEVAL;
			GUID action = WINTRUST_ACTION_GENERIC_VERIFY_V2;
			const LONG result = WinVerifyTrust(nullptr, &action, &trust);
			trust.dwStateAction = WTD_STATEACTION_CLOSE;
			WinVerifyTrust(nullptr, &action, &trust);
			return result;
		}
	}

	UiAccessTokenStatus QueryUiAccess(HANDLE process) {
		HANDLE raw = nullptr;
		if (!OpenProcessToken(process, TOKEN_QUERY, &raw)) return { false, GetLastError() };
		const Handle token(raw, CloseHandle);
		DWORD enabled = 0, bytes = 0;
		if (!GetTokenInformation(token.get(), TokenUIAccess, &enabled, sizeof(enabled), &bytes)) return { false, GetLastError() };
		return { enabled != 0, ERROR_SUCCESS };
	}

	bool IsProcessElevated(HANDLE process) {
		HANDLE raw = nullptr;
		if (!OpenProcessToken(process, TOKEN_QUERY, &raw)) return false;
		const Handle token(raw, CloseHandle);
		TOKEN_ELEVATION elevation{};
		DWORD bytes = 0;
		return GetTokenInformation(token.get(), TokenElevation, &elevation, sizeof(elevation), &bytes) && elevation.TokenIsElevated;
	}

	std::wstring ProcessUserSid(HANDLE process) {
		HANDLE raw = nullptr;
		if (!OpenProcessToken(process, TOKEN_QUERY, &raw)) return {};
		const Handle token(raw, CloseHandle);
		DWORD bytes = 0;
		GetTokenInformation(token.get(), TokenUser, nullptr, 0, &bytes);
		if (!bytes) return {};
		std::vector<BYTE> data(bytes);
		if (!GetTokenInformation(token.get(), TokenUser, data.data(), bytes, &bytes)) return {};
		LPWSTR sid = nullptr;
		if (!ConvertSidToStringSidW(reinterpret_cast<const TOKEN_USER*>(data.data())->User.Sid, &sid)) return {};
		const std::unique_ptr<wchar_t, decltype(&LocalFree)> freeSid(sid, LocalFree);
		return sid;
	}

	std::wstring InstalledUiAccessPath() {
		wchar_t directory[MAX_PATH]{};
		if (FAILED(SHGetFolderPathW(nullptr, CSIDL_PROGRAM_FILES, nullptr, SHGFP_TYPE_CURRENT, directory))) return {};
		return std::wstring(directory) + L"\\HugoLaunchTool\\HugoLaunchTool.exe";
	}

	DWORD VerifyExecutableSignature(const std::wstring& path) {
		return static_cast<DWORD>(VerifyTrustedSignature(path));
	}

	UiAccessLaunchResult RequestInstalledUiAccess(HWND owner, const std::wstring& panelArgument) {
		const auto current = QueryUiAccess();
		if (current.error) return { UiAccessLaunchStatus::Failed, current.error, L"无法读取当前 UIAccess 状态。" };
		if (current.enabled) return { UiAccessLaunchStatus::AlreadyEnabled, 0, L"当前进程已经启用 UIAccess。" };
		if (!IsPanelArgument(panelArgument)) return { UiAccessLaunchStatus::Failed, ERROR_INVALID_PARAMETER, L"重启参数无效。" };
		const auto executable = InstalledUiAccessPath();
		if (executable.empty() || GetFileAttributesW(executable.c_str()) == INVALID_FILE_ATTRIBUTES) {
			return { UiAccessLaunchStatus::Failed, ERROR_FILE_NOT_FOUND,
				L"尚未安装签名的 UIAccess 版本。请先解压 UIAccess 安装包，并运行 Install-UIAccess.ps1 完成本机签名和安装。" };
		}
		const auto signature = VerifyExecutableSignature(executable);
		if (signature != ERROR_SUCCESS) {
			return { UiAccessLaunchStatus::Failed, signature, L"UIAccess 程序的签名不受此电脑信任，请重新运行安装脚本。" };
		}
		auto handoff = LaunchSuccessor(owner, executable, panelArgument, true);
		if (handoff.error) {
			return { UiAccessLaunchStatus::Failed, handoff.error,
				handoff.error == ERROR_PRIVILEGE_NOT_HELD
					? L"新进程没有取得所需的 UIAccess 或管理员权限，原窗口继续运行。"
					: L"未能启动或确认新进程已准备好接管，原窗口继续运行。" };
		}
		return { UiAccessLaunchStatus::Relaunched, 0, L"已确认新进程获得 UIAccess，正在交接。", std::move(handoff.release) };
	}

	PanelHandoffResult RequestElevatedPanel(HWND owner, const std::wstring& panelArgument) {
		if (!IsOperationArgument(panelArgument)) return { ERROR_INVALID_PARAMETER };
		std::wstring executable(32768, L'\0');
		const DWORD length = GetModuleFileNameW(nullptr, executable.data(), static_cast<DWORD>(executable.size()));
		if (!length) return { GetLastError() };
		if (length >= executable.size()) return { ERROR_INSUFFICIENT_BUFFER };
		executable.resize(length);
		return LaunchSuccessor(owner, executable, panelArgument, false);
	}

	DWORD ParsePanelHandoff(std::wstring& arguments, PanelHandoff& handoff) {
		int count = 0;
		const auto command = L"HugoLaunchTool.exe " + arguments;
		LPWSTR* values = CommandLineToArgvW(command.c_str(), &count);
		if (!values) return GetLastError();
		const std::unique_ptr<void, decltype(&LocalFree)> cleanup(values, LocalFree);
		for (int i = 1; i < count; ++i) {
			std::wstring_view value(values[i]);
			if (!value.starts_with(kHandoffArgument)) continue;
			if (count != 3 || i != 2 || !IsPanelArgument(values[1])) return ERROR_INVALID_PARAMETER;
			value.remove_prefix(kHandoffArgument.size());
			const bool requireUiAccess = value.starts_with(L"ui:");
			if (!requireUiAccess && !value.starts_with(L"admin:")) return ERROR_INVALID_PARAMETER;
			const bool operation = IsOperationArgument(values[1]);
			if (!requireUiAccess && !operation) return ERROR_INVALID_PARAMETER;
			value.remove_prefix(requireUiAccess ? 3 : 6);
			const auto separator = value.find(L':');
			DWORD previousPid = 0;
			if (separator == std::wstring_view::npos || !ParsePid(value.substr(0, separator), previousPid)) return ERROR_INVALID_PARAMETER;
			const auto guid = value.substr(separator + 1);
			if (!IsGuid(guid)) return ERROR_INVALID_PARAMETER;
			handoff = { previousPid, std::wstring(kHandoffEventPrefix) + std::wstring(guid),
				requireUiAccess, !requireUiAccess || operation };
			arguments = values[1];
			break;
		}
		return ERROR_SUCCESS;
	}

	DWORD WaitForPanelHandoff(const PanelHandoff& handoff) {
		if (handoff.requireAdministrator && !IsProcessElevated()) return ERROR_PRIVILEGE_NOT_HELD;
		if (handoff.requireUiAccess) {
			const auto token = QueryUiAccess();
			if (!token.enabled) return token.error ? token.error : ERROR_PRIVILEGE_NOT_HELD;
		}
		const Handle ready(OpenEventW(EVENT_MODIFY_STATE, FALSE, (handoff.eventName + L".Ready").c_str()), CloseHandle);
		if (!ready) return GetLastError();
		const Handle release(OpenEventW(SYNCHRONIZE, FALSE, (handoff.eventName + L".Release").c_str()), CloseHandle);
		if (!release) return GetLastError();
		if (!SetEvent(ready.get())) return GetLastError();
		const auto result = WaitForSingleObject(release.get(), 30000);
		return result == WAIT_OBJECT_0 ? ERROR_SUCCESS : WaitError(result);
	}

	DWORD PrepareUiAccessHandoff(std::wstring& arguments) {
		int count = 0;
		const auto command = L"HugoLaunchTool.exe " + arguments;
		LPWSTR* values = CommandLineToArgvW(command.c_str(), &count);
		if (!values) return GetLastError();
		const std::unique_ptr<void, decltype(&LocalFree)> cleanup(values, LocalFree);
		constexpr std::wstring_view prefix = L"--uiaccess-parent=";
		std::wstring panelArgument;
		DWORD parent = 0;
		bool handoff = false;
		for (int i = 1; i < count; ++i) {
			const std::wstring_view value(values[i]);
			if (!value.starts_with(prefix)) continue;
			if (handoff) return ERROR_INVALID_PARAMETER;
			handoff = true;
			if (!ParsePid(value.substr(prefix.size()), parent)) return ERROR_INVALID_PARAMETER;
		}
		if (!handoff) return ERROR_SUCCESS;
		if (count != 3 || !parent || parent == GetCurrentProcessId()) return ERROR_INVALID_PARAMETER;
		for (int i = 1; i < count; ++i) if (IsPanelArgument(values[i])) panelArgument = values[i];
		if (panelArgument.empty()) return ERROR_INVALID_PARAMETER;
		const auto token = QueryUiAccess();
		if (token.error || !token.enabled) return token.error ? token.error : ERROR_PRIVILEGE_NOT_HELD;
		const Handle previous(OpenProcess(SYNCHRONIZE, FALSE, parent), CloseHandle);
		if (!previous) {
			const auto error = GetLastError();
			if (error != ERROR_INVALID_PARAMETER) return error;
		}
		else if (WaitForSingleObject(previous.get(), 15000) != WAIT_OBJECT_0) return ERROR_TIMEOUT;
		arguments = std::move(panelArgument);
		return ERROR_SUCCESS;
	}
}
