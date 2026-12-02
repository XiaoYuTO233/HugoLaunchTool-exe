#include "PanelInstance.h"

#include <sddl.h>

namespace HugoLaunchTool {
	namespace {
		constexpr DWORD kHandoffTimeout = 20000;

		DWORD LockMutex(HANDLE mutex, DWORD timeout) {
			const DWORD result = WaitForSingleObject(mutex, timeout);
			if (result == WAIT_OBJECT_0 || result == WAIT_ABANDONED) return ERROR_SUCCESS;
			return result == WAIT_TIMEOUT ? ERROR_TIMEOUT : GetLastError();
		}

		struct WindowLookup {
			const wchar_t* property;
			HWND window = nullptr;
		};

		BOOL CALLBACK FindPanel(HWND window, LPARAM parameter) {
			auto& lookup = *reinterpret_cast<WindowLookup*>(parameter);
			if (GetPropW(window, lookup.property) != window) return TRUE;
			lookup.window = window;
			return FALSE;
		}

		bool Request(HWND window, UINT message, WPARAM argument, LPARAM action, DWORD_PTR& result) {
			return SendMessageTimeoutW(window, message, argument, action,
				SMTO_BLOCK | SMTO_ABORTIFHUNG | SMTO_ERRORONEXIT, 2500, &result) != 0;
		}
	}

	PanelInstance::~PanelInstance() {
		Release();
		if (gateHeld_) ReleaseMutex(gate_.get());
	}

	DWORD PanelInstance::WaitForOwner(DWORD timeout) {
		const auto error = LockMutex(owner_.get(), timeout);
		if (!error) ownerHeld_ = true;
		return error;
	}

	DWORD PanelInstance::Acquire(PanelLaunchOptions& launch, const PanelHandoff& handoff) {
		sid_ = ProcessUserSid();
		if (sid_.empty()) return ERROR_INVALID_SID;
		windowProperty_ = L"HugoLaunchTool.GUI." + sid_;
		const std::wstring mutexPrefix = L"Local\\" + windowProperty_;

		// Scope access to this user, including both sides of UAC elevation in this session.
		const std::wstring sddl = L"D:P(A;;GA;;;SY)(A;;GA;;;" + sid_ + L")S:(ML;;NW;;;ME)";
		PSECURITY_DESCRIPTOR descriptor = nullptr;
		if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(sddl.c_str(), SDDL_REVISION_1, &descriptor, nullptr)) {
			return GetLastError();
		}
		const std::unique_ptr<void, decltype(&LocalFree)> freeDescriptor(descriptor, LocalFree);
		SECURITY_ATTRIBUTES security{ sizeof(security), descriptor, FALSE };
		constexpr DWORD access = SYNCHRONIZE | MUTEX_MODIFY_STATE;
		gate_.reset(CreateMutexExW(&security, (mutexPrefix + L".Start").c_str(), 0, access));
		if (!gate_) return GetLastError();
		owner_.reset(CreateMutexExW(&security, (mutexPrefix + L".Owner").c_str(), 0, access));
		if (!owner_) return GetLastError();
		activate_ = RegisterWindowMessageW(L"HugoLaunchTool.GUI.Activate");
		handoff_ = RegisterWindowMessageW(L"HugoLaunchTool.GUI.Handoff");
		if (!activate_ || !handoff_) return ERROR_INVALID_FUNCTION;

		if (const auto error = LockMutex(gate_.get(), kHandoffTimeout)) return error;
		gateHeld_ = true;
		const auto ownership = WaitForOwner(0);
		if (ownership && ownership != ERROR_TIMEOUT) return ownership;
		if (ownerHeld_ && !handoff.previousPid) return ERROR_SUCCESS;

		WindowLookup existing{ windowProperty_.c_str() };
		if (!ownerHeld_) EnumWindows(FindPanel, reinterpret_cast<LPARAM>(&existing));
		DWORD pid = 0;
		if (existing.window) GetWindowThreadProcessId(existing.window, &pid);

		if (handoff.previousPid) {
			if (!ownerHeld_ && pid != handoff.previousPid) return ERROR_BUSY;
			if (const auto error = WaitForPanelHandoff(handoff)) return error;
			return ownerHeld_ ? ERROR_SUCCESS : WaitForOwner(kHandoffTimeout);
		}

		const bool silent = launch.mode == PanelLaunchMode::Tray;
		const bool actionRequested = launch.action != PanelAction::None;
		if (existing.window && (silent || actionRequested) && IsProcessElevated() &&
			(!silent || QueryUiAccess().enabled)) {
			if (actionRequested) AllowSetForegroundWindow(pid);
			DWORD_PTR response = 0;
			if (Request(existing.window, handoff_, GetCurrentProcessId(), static_cast<LPARAM>(launch.action), response)) {
				if (response & PanelHandoffAccepted) {
					if (silent) {
						launch.mode = (response & PanelHandoffFromTray) ? PanelLaunchMode::Tray : PanelLaunchMode::Normal;
						launch.expandForLock = (response & PanelHandoffLockExpanded) != 0;
						if (response & PanelHandoffResumeMonitor) launch.action = PanelAction::Monitor;
					}
					return WaitForOwner(kHandoffTimeout);
				}
			}
		}
		if (existing.window && !silent) {
			AllowSetForegroundWindow(pid);
			DWORD_PTR activated = 0;
			if (Request(existing.window, activate_, 0, 0, activated) && activated) return ERROR_ALREADY_EXISTS;
		}
		const auto released = WaitForOwner(1000);
		return released == ERROR_TIMEOUT ? ERROR_ALREADY_EXISTS : released;
	}

	DWORD PanelInstance::Publish(HWND window) {
		// Activation only opens the panel. Handoff and action requests retain Windows' default message filtering.
		ChangeWindowMessageFilterEx(window, activate_, MSGFLT_ALLOW, nullptr);
		if (!SetPropW(window, windowProperty_.c_str(), window)) return GetLastError();
		ReleaseMutex(gate_.get());
		gateHeld_ = false;
		return ERROR_SUCCESS;
	}

	void PanelInstance::Unpublish(HWND window) const {
		RemovePropW(window, windowProperty_.c_str());
	}

	void PanelInstance::Release() {
		if (ownerHeld_) {
			ReleaseMutex(owner_.get());
			ownerHeld_ = false;
		}
	}

	bool PanelInstance::CanAcceptHandoff(DWORD pid, bool requireUiAccess) const {
		if (!pid || pid == GetCurrentProcessId()) return false;
		DWORD childSession = 0, ownSession = 0;
		if (!ProcessIdToSessionId(pid, &childSession) || !ProcessIdToSessionId(GetCurrentProcessId(), &ownSession) ||
			childSession != ownSession) return false;
		const HandoffEvent process(OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | SYNCHRONIZE, FALSE, pid), CloseHandle);
		return process && ProcessUserSid(process.get()) == sid_ && IsProcessElevated(process.get()) &&
			(!requireUiAccess || QueryUiAccess(process.get()).enabled) && WaitForSingleObject(process.get(), 0) == WAIT_TIMEOUT;
	}
}
