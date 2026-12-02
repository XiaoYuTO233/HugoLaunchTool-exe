#pragma once
#include <windows.h>

namespace HugoLaunchTool {

	// Keep window coordinates in physical pixels without changing another thread's DPI mode.
	class PhysicalCoordinates {
	public:
		PhysicalCoordinates() {
			if (!setContext_) { error = ERROR_CALL_NOT_IMPLEMENTED; return; }
			previous_ = setContext_(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
			if (!previous_) previous_ = setContext_(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE);
			if (!previous_) error = GetLastError();
		}
		~PhysicalCoordinates() { if (previous_) setContext_(previous_); }
		PhysicalCoordinates(const PhysicalCoordinates&) = delete;
		PhysicalCoordinates& operator=(const PhysicalCoordinates&) = delete;
		DWORD error = ERROR_SUCCESS;
	private:
		using SetContext = DPI_AWARENESS_CONTEXT(WINAPI*)(DPI_AWARENESS_CONTEXT);
		SetContext setContext_ = reinterpret_cast<SetContext>(
			GetProcAddress(GetModuleHandleW(L"user32.dll"), "SetThreadDpiAwarenessContext"));
		DPI_AWARENESS_CONTEXT previous_ = nullptr;
	};
}
