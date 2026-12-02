#pragma once

#include "LaunchPanel.h"
#include "UiAccessLaunch.h"

namespace HugoLaunchTool {

	enum PanelHandoffState : DWORD_PTR {
		PanelHandoffAccepted = 1,
		PanelHandoffFromTray = 2,
		PanelHandoffLockExpanded = 4,
		PanelHandoffResumeMonitor = 8
	};

	class PanelInstance {
	public:
		PanelInstance() = default;
		~PanelInstance();
		PanelInstance(const PanelInstance&) = delete;
		PanelInstance& operator=(const PanelInstance&) = delete;

		// ERROR_ALREADY_EXISTS means the existing panel remains active.
		DWORD Acquire(PanelLaunchOptions& launch, const PanelHandoff& handoff);
		DWORD Publish(HWND window);
		void Unpublish(HWND window) const;
		void Release();
		UINT ActivationMessage() const { return activate_; }
		UINT HandoffMessage() const { return handoff_; }
		bool CanAcceptHandoff(DWORD pid, bool requireUiAccess) const;

	private:
		DWORD WaitForOwner(DWORD timeout);
		std::wstring sid_;
		std::wstring windowProperty_;
		HandoffEvent gate_{ nullptr, CloseHandle };
		HandoffEvent owner_{ nullptr, CloseHandle };
		bool gateHeld_ = false;
		bool ownerHeld_ = false;
		UINT activate_ = 0;
		UINT handoff_ = 0;
	};

}
