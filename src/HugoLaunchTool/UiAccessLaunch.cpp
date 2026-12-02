#include "UiAccessLaunch.h"

#include <shlobj.h>
#include <shellapi.h>
#include <softpub.h>
#include <wintrust.h>

#include <array>
#include <limits>
#include <memory>
#include <string_view>

namespace HugoLaunchTool {
	namespace {
		using Handle = std::unique_ptr<void, decltype(&CloseHandle)>;
		constexpr std::array<std::wstring_view, 6> kPanelArguments{
			L"--gui", L"--gui-uiaccess", L"--gui-kill", L"--gui-monitor", L"--gui-start", L"--gui-restart"
		};
		bool IsPanelArgument(std::wstring_view value) {
			for (const auto allowed : kPanelArguments) if (value == allowed) return true;
			return false;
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

	std::wstring InstalledUiAccessPath() {
		wchar_t directory[MAX_PATH]{};
		if (FAILED(SHGetFolderPathW(nullptr, CSIDL_PROGRAM_FILES, nullptr, SHGFP_TYPE_CURRENT, directory))) return {};
		return std::wstring(directory) + L"\\HugoLaunchTool\\HugoLaunchTool.exe";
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
		const auto signature = VerifyTrustedSignature(executable);
		if (signature != ERROR_SUCCESS) {
			return { UiAccessLaunchStatus::Failed, static_cast<DWORD>(signature), L"UIAccess 程序的签名不受此电脑信任，请重新运行安装脚本。" };
		}
		const auto arguments = panelArgument + L" --uiaccess-parent=" + std::to_wstring(GetCurrentProcessId());
		SHELLEXECUTEINFOW request{};
		request.cbSize = sizeof(request);
		request.fMask = SEE_MASK_NOCLOSEPROCESS | SEE_MASK_NOASYNC | SEE_MASK_FLAG_NO_UI;
		request.hwnd = owner; request.lpVerb = L"runas"; request.lpFile = executable.c_str();
		request.lpParameters = arguments.c_str(); request.nShow = SW_SHOWNORMAL;
		if (!ShellExecuteExW(&request)) return { UiAccessLaunchStatus::Failed, GetLastError(), L"未能启动 UIAccess 版本，原窗口继续运行。" };
		const Handle child(request.hProcess, CloseHandle);
		if (!child) return { UiAccessLaunchStatus::Failed, ERROR_INVALID_HANDLE, L"无法确认新进程，原窗口继续运行。" };
		const auto status = QueryUiAccess(child.get());
		if (status.error || !status.enabled) return { UiAccessLaunchStatus::Failed,
			status.error ? status.error : ERROR_PRIVILEGE_NOT_HELD, L"新进程未获得 UIAccess，原窗口继续运行。请检查签名、安装目录及系统策略。" };
		return { UiAccessLaunchStatus::Relaunched, 0, L"已确认新进程获得 UIAccess，正在交接。" };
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
			const auto digits = value.substr(prefix.size());
			if (digits.empty()) return ERROR_INVALID_PARAMETER;
			for (const auto digit : digits) {
				if (digit < L'0' || digit > L'9' || parent > ((std::numeric_limits<DWORD>::max)() - (digit - L'0')) / 10) return ERROR_INVALID_PARAMETER;
				parent = parent * 10 + (digit - L'0');
			}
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
