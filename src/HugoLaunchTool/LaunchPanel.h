#pragma once

#include <Windows.h>

#include <optional>
#include <string_view>

namespace HugoLaunchTool {

	enum class PanelAction { None, Kill, Monitor, Restart, Start };

	std::optional<PanelAction> ParsePanelCommand(std::wstring_view arguments);
	int RunLaunchPanel(HINSTANCE instance, int showCommand, PanelAction initialAction, bool expandForLock = false);

}
