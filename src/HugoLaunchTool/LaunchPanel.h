#pragma once

#include <Windows.h>

#include <optional>
#include <string_view>

namespace HugoLaunchTool {

	struct PanelHandoff;
	enum class PanelAction { None, Kill, Monitor, Restart, Start };
	enum class PanelLaunchMode { Normal, Tray };

	struct PanelLaunchOptions {
		PanelAction action = PanelAction::None;
		PanelLaunchMode mode = PanelLaunchMode::Normal;
		bool expandForLock = false;
	};

	std::optional<PanelLaunchOptions> ParsePanelCommand(std::wstring_view arguments);
	int RunLaunchPanel(HINSTANCE instance, int showCommand, PanelLaunchOptions launch, const PanelHandoff& handoff);

}
