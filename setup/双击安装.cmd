@echo off
setlocal DisableDelayedExpansion
chcp 65001 >nul
title HugoLaunchTool 一键安装
echo 请先解压全部文件，再运行本脚本。
echo 安装将自动申请管理员权限，并在首次安装时询问本机证书信任。
echo.
if not exist "%~dp0Install-UIAccess.ps1" goto missing
"%SystemRoot%\System32\WindowsPowerShell\v1.0\powershell.exe" -NoProfile -ExecutionPolicy Bypass -File "%~dp0Install-UIAccess.ps1" -EasySetup
set "SETUP_EXIT=%ERRORLEVEL%"
if not "%SETUP_EXIT%"=="0" goto failed
echo.
echo 安装成功，已创建桌面和开始菜单快捷方式，并启动软件。
echo 以后直接双击桌面上的 HugoLaunchTool，不需要再次安装证书。
echo 按任意键关闭此窗口。
pause >nul
exit /b 0

:missing
echo 安装文件不完整。请将 ZIP 中的所有文件解压到同一文件夹，再双击本脚本。
pause
exit /b 1

:failed
echo.
echo 安装未完成或已取消。请查看上方错误提示。
echo 请确认已同意管理员授权和证书信任；更新时请先退出正在运行的 HugoLaunchTool。
pause
exit /b %SETUP_EXIT%
