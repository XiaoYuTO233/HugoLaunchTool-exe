#include "UiAccessLaunch.h"
#include <iostream>
#include <stdexcept>

int wmain() {
	using namespace HugoLaunchTool;
	int checks = 0;
	const auto check = [&](bool passed, const char* message) { ++checks; if (!passed) throw std::runtime_error(message); };
	try {
		const auto token = QueryUiAccess();
		check(token.error == 0, "current token is readable");
		check(QueryUiAccess(nullptr).error != 0, "invalid process handle is reported");
		std::wstring regular = L"--gui-monitor";
		check(PrepareUiAccessHandoff(regular) == 0 && regular == L"--gui-monitor", "ordinary arguments are preserved");
		for (const auto text : { L"--gui --uiaccess-parent=0", L"--gui --uiaccess-parent=-1",
			L"--gui --uiaccess-parent=4294967296", L"--gui --uiaccess-parent=1 --uiaccess-parent=2" }) {
			std::wstring arguments(text);
			check(PrepareUiAccessHandoff(arguments) == ERROR_INVALID_PARAMETER, "malformed parent handoff is rejected");
		}
		auto self = L"--gui --uiaccess-parent=" + std::to_wstring(GetCurrentProcessId());
		check(PrepareUiAccessHandoff(self) == ERROR_INVALID_PARAMETER, "a process must never wait for itself");
		if (!token.enabled) {
			std::wstring other = L"--gui --uiaccess-parent=1";
			check(PrepareUiAccessHandoff(other) == ERROR_PRIVILEGE_NOT_HELD, "ordinary process cannot impersonate a UIAccess handoff");
			check(RequestInstalledUiAccess(nullptr, L"--kill").error == ERROR_INVALID_PARAMETER, "handoff accepts only GUI actions");
		}
		std::cout << "PASS: " << checks << " UIAccess launch checks\n";
		return 0;
	}
	catch (const std::exception& error) { std::cerr << "FAIL: " << error.what() << '\n'; return 1; }
}
