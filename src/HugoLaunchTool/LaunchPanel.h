#pragma once

#include <Windows.h>

#include <optional>
#include <string_view>

namespace HugoLaunchTool {

	enum class PanelAction { None, Kill, Monitor, Restart, Start };
	enum class PanelLaunchMode { Normal, ExpandForLock, Tray };

	struct PanelLaunchOptions {
		PanelAction action = PanelAction::None;
		PanelLaunchMode mode = PanelLaunchMode::Normal;
	};

	std::optional<PanelLaunchOptions> ParsePanelCommand(std::wstring_view arguments);
	int RunLaunchPanel(HINSTANCE instance, int showCommand, PanelLaunchOptions launch);

}
