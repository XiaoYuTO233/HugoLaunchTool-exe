#include "LaunchMessages.h"

#include "WinUtils/WinUtils.h"

#include <winsvc.h>

namespace HugoLaunchTool {
	namespace {
		std::wstring_view StageLabel(OperationStage stage) {
			switch (stage) {
			case OperationStage::AcquireOperationLock: return L"获取操作权限";
			case OperationStage::SnapshotProcesses: return L"获取进程快照";
			case OperationStage::EnumerateProcesses: return L"枚举进程";
			case OperationStage::OpenTargetProcess: return L"打开进程";
			case OperationStage::TerminateTargetProcess: return L"终止进程";
			case OperationStage::OpenServiceManager: return L"连接服务控制管理器";
			case OperationStage::OpenTargetService: return L"打开希沃核心服务";
			case OperationStage::SubmitServiceStart: return L"启动希沃核心服务";
			case OperationStage::QueryServiceStatus: return L"查询希沃核心服务状态";
			case OperationStage::WaitForService: return L"等待希沃核心服务进入运行状态";
			case OperationStage::RequestElevation: return L"申请管理员权限";
			case OperationStage::ReadStartupRegistration: return L"读取登录计划任务";
			case OperationStage::WriteStartupRegistration: return L"更新登录计划任务";
			}
			return L"执行操作";
		}

		void AppendLine(std::wstring& text, std::wstring_view line) {
			if (line.empty()) return;
			if (!text.empty()) text += L"\r\n";
			text += line;
		}
	}

	std::wstring FormatOperationError(const OperationError& error) {
		const auto code = L"（错误码 " + std::to_wstring(error.code) + L"）";
		if (error.stage == OperationStage::AcquireOperationLock && error.code == ERROR_BUSY) {
			return L"另一个 HugoLaunchTool 正在操作" + code + L"。请先在该实例停止监控，或等当前操作完成后重试。";
		}
		if (error.stage == OperationStage::RequestElevation && error.code == ERROR_CANCELLED) {
			return L"已取消管理员授权" + code;
		}
		if (error.stage == OperationStage::WriteStartupRegistration) {
			if (error.code == ERROR_CANCELLED) return L"已取消管理员授权" + code;
			if (error.code == ERROR_INVALID_OWNER || error.code == ERROR_ELEVATION_REQUIRED) {
				return L"登录任务需要当前账户的管理员授权" + code + L"。请使用同一管理员账户确认 UAC。";
			}
			if (error.code == ERROR_FILE_NOT_FOUND || error.code == ERROR_PATH_NOT_FOUND) {
				return L"找不到 Program Files 中的 UIAccess 安装版" + code + L"。请先运行便捷安装包。";
			}
			if (error.code == ERROR_INVALID_DATA || error.code == ERROR_BAD_PATHNAME) {
				return L"安装版的路径或 UIAccess 清单无效" + code + L"。请重新安装。";
			}
			if (error.code == static_cast<DWORD>(TRUST_E_NOSIGNATURE) || error.code == static_cast<DWORD>(CERT_E_UNTRUSTEDROOT) ||
				error.code == static_cast<DWORD>(CERT_E_EXPIRED) || error.code == static_cast<DWORD>(TRUST_E_BAD_DIGEST)) {
				return L"安装版的签名无效或不受信任" + code + L"。请重新安装。";
			}
		}
		if (error.stage == OperationStage::WaitForService && error.code == ERROR_TIMEOUT) {
			return L"等待希沃核心服务进入运行状态超时" + code;
		}
		if (error.stage == OperationStage::OpenTargetService && error.code == ERROR_SERVICE_DOES_NOT_EXIST) {
			return L"找不到希沃核心服务" + code + L"。请确认本机已安装希沃软件。";
		}
		if (error.stage == OperationStage::SubmitServiceStart && error.code == ERROR_SERVICE_DISABLED) {
			return L"希沃核心服务已禁用，无法启动" + code;
		}
		if (error.stage == OperationStage::WaitForService && error.code == ERROR_SERVICE_NOT_ACTIVE) {
			return L"希沃核心服务在进入运行状态前已停止" + code;
		}

		std::wstring message = std::wstring(StageLabel(error.stage)) + L"失败" + code;
		auto description = WinUtils::GetWindowsErrorMsg(error.code);
		if (const auto end = description.find_last_not_of(L"\r\n \t"); end != std::wstring::npos) {
			description.resize(end + 1);
			message += L"。" + description;
		}
		return message;
	}

	OperationMessage DescribeProcessResult(const ProcessResult& result, bool includeMissing) {
		if (!includeMissing && result.processes.empty() && !result.scanError) return {};

		OperationMessage message;
		std::size_t requested = 0;
		std::size_t failed = 0;
		for (const auto& process : result.processes) {
			const auto target = std::wstring(process.name) + L"（PID " + std::to_wstring(process.pid) + L"）";
			if (process.error) {
				++failed;
				AppendLine(message.details, target + L" " + FormatOperationError(*process.error));
			}
			else {
				++requested;
				AppendLine(message.details, target + L" 已发送终止请求");
			}
		}
		if (includeMissing) {
			for (const auto name : result.notFound) {
				AppendLine(message.details, L"未找到 " + std::wstring(name));
			}
		}
		if (result.scanError) AppendLine(message.details, FormatOperationError(*result.scanError));

		message.failed = failed != 0 || result.scanError.has_value();
		if (result.processes.empty()) {
			message.summary = result.scanError ? L"扫描希沃进程失败" : L"未发现待处理的希沃进程";
			return message;
		}
		message.summary = L"已向 " + std::to_wstring(requested) + L" 个进程发送终止请求";
		if (failed != 0) message.summary += L"，" + std::to_wstring(failed) + L" 个失败";
		if (result.scanError) message.summary += L"，扫描未完成";
		return message;
	}

	OperationMessage DescribeServiceStart(const ServiceStartResult& result) {
		switch (result.status) {
		case ServiceStartStatus::Started:
			return { L"希沃核心服务已启动", {} };
		case ServiceStartStatus::AlreadyRunning:
			return { L"希沃核心服务已在运行", {} };
		case ServiceStartStatus::Failed:
			if (result.error && result.error->stage == OperationStage::WaitForService && result.error->code == ERROR_TIMEOUT) {
				return { L"等待希沃核心服务启动超时", FormatOperationError(*result.error), true };
			}
			return { L"启动希沃核心服务失败", result.error ? FormatOperationError(*result.error) : L"", true };
		}
		return { L"无法确认希沃核心服务的启动结果", L"", true };
	}

	OperationMessage DescribeRestartResult(const RestartResult& result) {
		const auto processes = DescribeProcessResult(result.processes);
		const auto service = DescribeServiceStart(result.service);
		OperationMessage message;
		message.summary = processes.failed ? L"进程处理有失败，" : L"进程处理完成，";
		message.summary += service.summary;
		message.failed = processes.failed || service.failed;
		AppendLine(message.details, L"进程处理  " + processes.summary);
		AppendLine(message.details, processes.details);
		AppendLine(message.details, L"服务启动  " + service.summary);
		AppendLine(message.details, service.details);
		return message;
	}

	std::wstring DescribeServiceState(DWORD state) {
		switch (state) {
		case SERVICE_STOPPED: return L"已停止";
		case SERVICE_START_PENDING: return L"正在启动";
		case SERVICE_STOP_PENDING: return L"正在停止";
		case SERVICE_RUNNING: return L"正在运行";
		case SERVICE_CONTINUE_PENDING: return L"正在恢复";
		case SERVICE_PAUSE_PENDING: return L"正在暂停";
		case SERVICE_PAUSED: return L"已暂停";
		}
		return L"未知";
	}

}
