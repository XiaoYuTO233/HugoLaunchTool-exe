/*
 * Copyright 2025-2026 howdy213, JYardX
 *
 * This file is part of HugoProgs.
 *
 * HugoProgs is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * HugoProgs is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with HugoProgs. If not, see <https://www.gnu.org/licenses/>.
 */

#include "WinUtils/WinUtils.h"
#include "WinUtils/Console.h"
#include "WinUtils/Logger.h"
#include "WinUtils/CmdParser.h"
#include "WinUtils/StrConvert.h"

#include "LaunchMessages.h"
#include "LaunchOperations.h"
#include "LaunchPanel.h"
#include "LockWindowDetector.h"

#include <cstdio>
#include <exception>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <string>
#include <thread>
#include <utility>

using namespace std;
using namespace WinUtils;
using namespace HugoLaunchTool;
Console console;

namespace {
	class LaunchLogFile final : public LogOutputStrategy {
	public:
		LaunchLogFile(wstring path, shared_ptr<LogFormatter> formatter)
			: LogOutputStrategy(move(formatter)), path_(move(path)) {}

		void Output(LogLevel level, wstring_view message) noexcept override {
			try {
				auto record = WideToUtf8(GetFormatter()->Format(level, message));
				record += "\r\n";
				const HANDLE file = CreateFileW(path_.c_str(), FILE_APPEND_DATA,
					FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
					nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
				if (file == INVALID_HANDLE_VALUE) return;
				DWORD written = 0;
				WriteFile(file, record.data(), static_cast<DWORD>(record.size()), &written, nullptr);
				CloseHandle(file);
			}
			catch (...) {
				// Keep the operation result available even if its file record cannot be written.
			}
		}

	private:
		wstring path_;
	};
}

int PrintResult(const OperationMessage& result) {
	wstring text = result.summary;
	if (!result.details.empty()) text += L"\r\n" + result.details;
	if (result.failed) {
		wcerr << text << endl;
		WuLog::Error(text);
		return 1;
	}
	wcout << text << endl;
	WuLog::Info(text);
	return 0;
}

void StartMonitorAndWaitForStop() {
	exception_ptr monitorError;
	jthread worker([&](stop_token stopToken) {
		try {
			bool hadFailure = false;
			MonitorSeewoProcesses(stopToken, [&](const ProcessResult& result) {
				const bool failed = !result.Succeeded();
				if (failed && !hadFailure) PrintResult(DescribeProcessResult(result, false));
				hadFailure = failed;
			});
		}
		catch (...) {
			monitorError = current_exception();
		}
	});

	wcout << L"希沃进程监控已启动，按任意键停止..." << endl;
	if (console.get() != EOF) worker.request_stop();
	worker.join();
	if (monitorError) rethrow_exception(monitorError);

	wcout << L"监控已停止" << endl;
	WuLog::Info(L"Seewo process monitoring stopped");
}

void PrintHelp() {
	wcout << L"用法: HugoLaunchTool.exe [选项]\n"
		<< L"选项:\n"
		<< L"  --start, -start     启动希沃核心服务\n"
		<< L"  --stop, -stop       持续监控并停止希沃进程（按键退出）\n"
		<< L"  --kill, -kill       单次停止希沃进程（立即终止）\n"
		<< L"  --restart, -restart 重启希沃相关进程\n"
		<< L"  --diagnose-windows  单次窗口检测诊断（无需管理员权限）\n"
		<< L"  --help, -h          显示此帮助\n"
		<< L"无参数或使用 --gui 时打开图形面板\n";
}

PanelAction ParseConsoleAction(const CmdParser& parser) {
	if (parser.hasCommand(L"start")) return PanelAction::Start;
	if (parser.hasCommand(L"stop")) return PanelAction::Monitor;
	if (parser.hasCommand(L"kill")) return PanelAction::Kill;
	if (parser.hasCommand(L"restart")) return PanelAction::Restart;
	return PanelAction::None;
}

int WINAPI wWinMain(_In_ HINSTANCE hInstance,
	_In_opt_ HINSTANCE hPrevInstance,
	_In_ LPWSTR lpCmdLine,
	_In_ int nShowCmd)
{
	const wstring cmdLine = lpCmdLine ? lpCmdLine : L"";
	const auto panelAction = ParsePanelCommand(cmdLine);
	try {
		auto& logger = LoggerCore::Inst();
		const auto formatter = logger.GetDefaultFormatter();
		logger.AddStrategy<LaunchLogFile>(GetCurrentProcessDir() + L"HugoLaunchTool.log", formatter);
		logger.AddDebugStrategy(formatter);
		logger.EnableApartment(DftLogger);
		if (panelAction) {
			EnableDpiAwareness();
			return RunLaunchPanel(hInstance, nShowCmd, *panelAction);
		}
		console.attach();
		try {
			console.setLocale();
		}
		catch (const runtime_error&) {
			WuLog::Warn(L"无法使用系统区域设置，命令行将使用默认设置。");
		}

		CmdParser parser(true);
		const bool parseOk = parser.parse(cmdLine);
		if (parseOk && (parser.hasCommand(L"help") || parser.hasCommand(L"h"))) {
			PrintHelp();
			return 0;
		}
		if (!parseOk) return PrintResult({ L"命令行解析失败", {}, true });
		if (parser.hasCommand(L"diagnose-windows")) {
			const auto scan = ScanTopLevelWindows();
			return PrintResult({ L"窗口检测诊断完成（完整报告同时写入日志）", FormatWindowDiagnostics(scan),
				scan.enumerationError != ERROR_SUCCESS || scan.dpiError != ERROR_SUCCESS });
		}
		const auto action = ParseConsoleAction(parser);
		if (action == PanelAction::None) return PrintResult({ L"未知选项，使用 --help 查看帮助", {}, true });
		DWORD inputMode = 0;
		const bool graphicalMonitor = action == PanelAction::Monitor &&
			!GetConsoleMode(GetStdHandle(STD_INPUT_HANDLE), &inputMode);

		const auto elevation = RequestAdministrator(cmdLine);
		if (elevation.status == ElevationStatus::Relaunched) return 0;
		if (elevation.status == ElevationStatus::Failed) {
			const auto message = FormatOperationError(*elevation.error);
			if (graphicalMonitor) {
				MessageBoxW(nullptr, message.c_str(), L"HugoLaunchTool", MB_OK | MB_ICONWARNING);
			}
			return PrintResult({ message, {}, true });
		}
		EnableDpiAwareness();
		if (graphicalMonitor) return RunLaunchPanel(hInstance, nShowCmd, action);

		const OperationLock operationLock;
		if (operationLock.Error()) return PrintResult({ FormatOperationError(*operationLock.Error()), {}, true });
		switch (action) {
		case PanelAction::Start: return PrintResult(DescribeServiceStart(StartSeewoService()));
		case PanelAction::Kill: return PrintResult(DescribeProcessResult(StopSeewoProcesses()));
		case PanelAction::Restart: return PrintResult(DescribeRestartResult(RestartSeewo()));
		case PanelAction::Monitor:
			StartMonitorAndWaitForStop();
			return 0;
		case PanelAction::None: return 1;
		}
		return 1;
	}
	catch (const exception& e) {
		const auto message = L"致命错误：" + ConvertString<wstring>(e.what());
		if (panelAction) MessageBoxW(nullptr, message.c_str(), L"HugoLaunchTool", MB_OK | MB_ICONERROR);
		else wcerr << message << endl;
		WuLog::Error(message);
		return 1;
	}
}
