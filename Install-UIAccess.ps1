[CmdletBinding(SupportsShouldProcess = $true)]
param(
    [string]$ExecutablePath,
    [switch]$TrustLocalCertificate,
    [switch]$Launch,
    [switch]$CreateShortcuts,
    [switch]$EasySetup,
    [switch]$ConfigureLoginStartup,
    [ValidatePattern('^S-1-[0-9]+(-[0-9]+)+$')][string]$LoginUserSid
)

$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest
if ($EasySetup) { $CreateShortcuts = $true; $Launch = $true; $ConfigureLoginStartup = $true }
if (-not $ExecutablePath) { $ExecutablePath = Join-Path $PSScriptRoot 'HugoLaunchTool-UIAccess.exe' }
$source = (Resolve-Path -LiteralPath $ExecutablePath).ProviderPath
function Get-ExecutableMachine([string]$Path) {
    $image = [IO.File]::ReadAllBytes($Path)
    if ($image.Length -lt 64 -or $image[0] -ne 0x4d -or $image[1] -ne 0x5a) { throw 'The input is not a Windows executable.' }
    $peOffset = [BitConverter]::ToInt32($image, 0x3c)
    if ($peOffset -lt 64 -or $peOffset -gt $image.Length - 6 -or [BitConverter]::ToUInt32($image, $peOffset) -ne 0x4550) { throw 'Invalid PE header.' }
    return [BitConverter]::ToUInt16($image, $peOffset + 4)
}
$machine = Get-ExecutableMachine $source
$launcherSource = Join-Path $PSScriptRoot 'HugoLaunchTool-Login.exe'
if (-not (Test-Path -LiteralPath $launcherSource -PathType Leaf)) {
    if ($EasySetup) { throw 'The installation package is missing HugoLaunchTool-Login.exe.' }
    $launcherSource = $null
}
if ($launcherSource -and (Get-ExecutableMachine $launcherSource) -ne $machine) { throw 'The login launcher architecture must match the application.' }
if ($machine -eq 0x8664) {
    if (-not [Environment]::Is64BitOperatingSystem) { throw 'This x64 executable requires 64-bit Windows.' }
    $programFiles = [Environment]::GetEnvironmentVariable('ProgramW6432')
    if (-not $programFiles) { $programFiles = [Environment]::GetFolderPath('ProgramFiles') }
} elseif ($machine -eq 0x14c) {
    $programFiles = [Environment]::GetFolderPath('ProgramFiles')
    if ([Environment]::Is64BitOperatingSystem) { $programFiles = [Environment]::GetFolderPath('ProgramFilesX86') }
} else { throw 'Only x64 and Win32 executables are supported.' }
$destination = Join-Path $programFiles 'HugoLaunchTool'
$installed = Join-Path $destination 'HugoLaunchTool.exe'
$installedLauncher = Join-Path $destination 'HugoLaunchTool-Login.exe'
if (-not $PSCmdlet.ShouldProcess($installed, 'Sign and install the UIAccess application')) { return }

$identity = [Security.Principal.WindowsIdentity]::GetCurrent()
if ($ConfigureLoginStartup -and -not $LoginUserSid) { $LoginUserSid = $identity.User.Value }
$principal = New-Object Security.Principal.WindowsPrincipal($identity)
if (-not $principal.IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)) {
    $arguments = '-NoProfile -ExecutionPolicy Bypass -File "' + $PSCommandPath + '" -ExecutablePath "' + $source + '"'
    if ($TrustLocalCertificate) { $arguments += ' -TrustLocalCertificate' }
    if ($Launch) { $arguments += ' -Launch' }
    if ($CreateShortcuts) { $arguments += ' -CreateShortcuts' }
    if ($EasySetup) { $arguments += ' -EasySetup' }
    if ($ConfigureLoginStartup) { $arguments += ' -ConfigureLoginStartup -LoginUserSid ' + $LoginUserSid }
    $child = Start-Process (Join-Path $env:SystemRoot 'System32\WindowsPowerShell\v1.0\powershell.exe') -Verb RunAs -ArgumentList $arguments -Wait -PassThru
    if ($child.ExitCode -ne 0) { throw "UIAccess installation failed or was cancelled (exit code $($child.ExitCode))." }
    return
}

if (-not ('HugoLaunchTool.ManifestReader' -as [type])) {
    Add-Type -TypeDefinition @'
using System;
using System.Runtime.InteropServices;
using System.Text;
namespace HugoLaunchTool {
    public static class ManifestReader {
        [DllImport("kernel32", CharSet = CharSet.Unicode, SetLastError = true)] static extern IntPtr LoadLibraryEx(string path, IntPtr file, uint flags);
        [DllImport("kernel32", SetLastError = true)] static extern IntPtr FindResource(IntPtr module, IntPtr name, IntPtr type);
        [DllImport("kernel32")] static extern IntPtr LoadResource(IntPtr module, IntPtr resource);
        [DllImport("kernel32")] static extern IntPtr LockResource(IntPtr resource);
        [DllImport("kernel32")] static extern uint SizeofResource(IntPtr module, IntPtr resource);
        [DllImport("kernel32")] static extern bool FreeLibrary(IntPtr module);
        public static string Read(string path) {
            IntPtr module = LoadLibraryEx(path, IntPtr.Zero, 0x22);
            if (module == IntPtr.Zero) throw new System.ComponentModel.Win32Exception();
            try {
                IntPtr resource = FindResource(module, new IntPtr(1), new IntPtr(24));
                if (resource == IntPtr.Zero) throw new InvalidOperationException("The executable has no embedded application manifest.");
                uint count = SizeofResource(module, resource);
                if (count == 0 || count > 1048576) throw new InvalidOperationException("Invalid manifest size.");
                IntPtr data = LockResource(LoadResource(module, resource));
                if (data == IntPtr.Zero) throw new InvalidOperationException("Cannot read application manifest.");
                byte[] bytes = new byte[count]; Marshal.Copy(data, bytes, 0, (int)count);
                return Encoding.UTF8.GetString(bytes).Trim('\0', '\uFEFF');
            } finally { FreeLibrary(module); }
        }
    }
}
'@
}
[xml]$manifest = [HugoLaunchTool.ManifestReader]::Read($source)
$execution = $manifest.SelectSingleNode('//*[local-name()="requestedExecutionLevel"]')
if (-not $execution -or $execution.GetAttribute('uiAccess') -ne 'true') {
    throw 'The input must be built with build.ps1 -UIAccess. A normal EXE cannot acquire UIAccess by signing alone.'
}
if ($launcherSource) {
    [xml]$launcherManifest = [HugoLaunchTool.ManifestReader]::Read($launcherSource)
    $launcherLevel = $launcherManifest.SelectSingleNode('//*[local-name()="requestedExecutionLevel"]')
    if (-not $launcherLevel -or $launcherLevel.GetAttribute('level') -ne 'asInvoker' -or
        $launcherLevel.GetAttribute('uiAccess') -ne 'false') {
        throw 'The login launcher must use the asInvoker manifest without UIAccess.'
    }
}

$subject = 'CN=HugoLaunchTool Local UIAccess Signing'
$certificate = Get-ChildItem Cert:\LocalMachine\My | Where-Object {
    $_.Subject -eq $subject -and $_.HasPrivateKey -and $_.NotAfter -gt (Get-Date).AddDays(1) -and
    (@($_.Extensions | Where-Object { $_.Oid.Value -eq '2.5.29.37' } | ForEach-Object { $_.EnhancedKeyUsages } | ForEach-Object { $_.Value }) -contains '1.3.6.1.5.5.7.3.3')
} | Sort-Object NotAfter -Descending | Select-Object -First 1
$alreadyTrusted = $certificate -and (Test-Path ('Cert:\LocalMachine\Root\' + $certificate.Thumbprint))
if (-not $alreadyTrusted -and -not $TrustLocalCertificate) {
    $consent = 'This will generate or reuse a LOCAL, non-exportable code-signing key, trust its public certificate on THIS computer, and install HugoLaunchTool in Program Files. No private key is uploaded or included in the package. Continue?'
    if ($EasySetup) {
        Add-Type -AssemblyName System.Windows.Forms
        $message = "安装程序将：`n`n1. 在本机生成或复用专用签名证书，并将其加入本机受信任的根证书。`n2. 签名 HugoLaunchTool 并安装到 Program Files。`n3. 为启动安装的管理员账户设置登录自启动，更新时保留已关闭的状态。`n4. 创建桌面和开始菜单快捷方式，然后启动软件。`n`n私钥不可导出，仅保存在这台电脑，不会上传。证书信任通常只需确认一次，重启电脑后仍有效。`n`n是否同意并开始安装？"
        $accepted = [System.Windows.Forms.MessageBox]::Show($message, 'HugoLaunchTool 安装确认',
            [System.Windows.Forms.MessageBoxButtons]::YesNo, [System.Windows.Forms.MessageBoxIcon]::Warning,
            [System.Windows.Forms.MessageBoxDefaultButton]::Button2) -eq [System.Windows.Forms.DialogResult]::Yes
    } else { $accepted = $PSCmdlet.ShouldContinue($consent, 'Enable UIAccess on this computer') }
    if (-not $accepted) { throw 'Installation cancelled before changing certificate trust.' }
}

$createdCertificate = $false
$addedTrust = $false
$installedSuccessfully = $false
$staged = $null
$stagedLauncher = $null
function Stage-SignedExecutable([string]$SourcePath, [string]$StagedPath) {
    Copy-Item -LiteralPath $SourcePath -Destination $StagedPath
    $signature = Set-AuthenticodeSignature -LiteralPath $StagedPath -Certificate $certificate -HashAlgorithm SHA256
    if ($signature.Status -ne 'Valid' -or (Get-AuthenticodeSignature -LiteralPath $StagedPath).Status -ne 'Valid') {
        throw "Signature validation failed: $($signature.StatusMessage)"
    }
}
try {
    if (-not $certificate) {
        $certificate = New-SelfSignedCertificate -Type CodeSigningCert -Subject $subject -FriendlyName 'HugoLaunchTool Local UIAccess Signing' `
            -CertStoreLocation Cert:\LocalMachine\My -KeyExportPolicy NonExportable -KeyLength 3072 -HashAlgorithm SHA256 -NotAfter (Get-Date).AddYears(2)
        $createdCertificate = $true
    }
    if (-not (Test-Path ('Cert:\LocalMachine\Root\' + $certificate.Thumbprint))) {
        $root = [Security.Cryptography.X509Certificates.X509Store]::new('Root', 'LocalMachine')
        try {
            $root.Open([Security.Cryptography.X509Certificates.OpenFlags]::ReadWrite)
            $public = [Security.Cryptography.X509Certificates.X509Certificate2]::new([byte[]]$certificate.Export([Security.Cryptography.X509Certificates.X509ContentType]::Cert))
            $root.Add($public)
            $addedTrust = $true
        } finally { $root.Close() }
    }
    New-Item -ItemType Directory -Path $destination -Force | Out-Null
    if ((Get-Item -LiteralPath $destination).Attributes -band [IO.FileAttributes]::ReparsePoint) { throw 'The install directory must not be a reparse point.' }
    $staged = Join-Path $destination ('HugoLaunchTool-' + [guid]::NewGuid() + '.new.exe')
    Stage-SignedExecutable $source $staged
    if ($launcherSource) {
        $stagedLauncher = Join-Path $destination ('HugoLaunchTool-Login-' + [guid]::NewGuid() + '.new.exe')
        Stage-SignedExecutable $launcherSource $stagedLauncher
    }
    Move-Item -LiteralPath $staged -Destination $installed -Force
    $staged = $null
    $installedSuccessfully = $true
    if ($stagedLauncher) {
        Move-Item -LiteralPath $stagedLauncher -Destination $installedLauncher -Force
        $stagedLauncher = $null
    }
    foreach ($name in @('LICENSE', 'LICENSE-WinUtils', 'HugoLaunchTool.md')) {
        $file = Join-Path $PSScriptRoot $name
        if (Test-Path -LiteralPath $file) { Copy-Item -LiteralPath $file -Destination $destination -Force }
    }
    $shortcutPaths = @()
    if ($CreateShortcuts) {
        $desktop = [Environment]::GetFolderPath('CommonDesktopDirectory')
        $startMenu = Join-Path ([Environment]::GetFolderPath('CommonPrograms')) 'HugoLaunchTool'
        $shell = New-Object -ComObject WScript.Shell
        try {
            foreach ($directory in @($desktop, $startMenu)) {
                New-Item -ItemType Directory -Path $directory -Force | Out-Null
                $shortcutPath = Join-Path $directory 'HugoLaunchTool.lnk'
                $shortcut = $shell.CreateShortcut($shortcutPath)
                try {
                    $shortcut.TargetPath = $installed
                    $shortcut.Arguments = '--gui'
                    $shortcut.WorkingDirectory = $destination
                    $shortcut.IconLocation = "$installed,0"
                    $shortcut.Description = 'HugoLaunchTool (UIAccess)'
                    $shortcut.Save()
                } finally { [void][Runtime.InteropServices.Marshal]::FinalReleaseComObject($shortcut) }
                $shortcutPaths += $shortcutPath
            }
        } finally { [void][Runtime.InteropServices.Marshal]::FinalReleaseComObject($shell) }
    }
    Write-Host "Installed: $installed"
    Write-Host "Local certificate thumbprint: $($certificate.Thumbprint)"
    Write-Host 'Private key: non-exportable, stored only in the local machine certificate store.'
    $loginStartupStatus = 'NotRequested'
    $loginStartupError = $null
    if ($ConfigureLoginStartup) {
        if ($identity.User.Value -ne $LoginUserSid) {
            $loginStartupStatus = 'DifferentAccount'
            Write-Warning '本次使用另一管理员账户授权，已跳过登录任务和旧自启动迁移。当前用户仍可使用快捷方式。'
        } else {
            try {
                $start = New-Object System.Diagnostics.ProcessStartInfo
                $start.FileName = $installedLauncher
                $start.Arguments = '--startup-task=install:' + $LoginUserSid
                $start.UseShellExecute = $false
                $configuration = [System.Diagnostics.Process]::Start($start)
                try {
                    if (-not $configuration.WaitForExit(30000)) { throw '等待登录任务配置结果超时。' }
                    if ($configuration.ExitCode -ne 0) {
                        throw ('登录任务配置返回错误码 ' + $configuration.ExitCode + '。')
                    }
                } finally { $configuration.Dispose() }
                $loginStartupStatus = 'Verified'
                Write-Host '登录任务已配置并回读验证。已有的关闭状态已保留。'
            } catch {
                $loginStartupStatus = 'Failed'
                $loginStartupError = $_.Exception.Message
                Write-Warning ('无法确认登录任务配置。可继续用快捷方式启动，随后在面板检查状态。' + $loginStartupError)
            }
        }
    }
    $launchedProcessId = $null
    if ($Launch) { $launchedProcessId = (Start-Process -FilePath $installed -ArgumentList '--gui' -PassThru).Id }
    [pscustomobject]@{ ExecutablePath = $installed; CertificateThumbprint = $certificate.Thumbprint; CertificateCreated = $createdCertificate; TrustAdded = $addedTrust; ShortcutPaths = $shortcutPaths; LaunchedProcessId = $launchedProcessId; LoginStartupStatus = $loginStartupStatus; LoginStartupError = $loginStartupError }
} finally {
    if ($staged -and (Test-Path -LiteralPath $staged)) { Remove-Item -LiteralPath $staged -Force }
    if ($stagedLauncher -and (Test-Path -LiteralPath $stagedLauncher)) { Remove-Item -LiteralPath $stagedLauncher -Force }
    if (-not $installedSuccessfully -and $certificate) {
        if ($addedTrust) { Remove-Item ('Cert:\LocalMachine\Root\' + $certificate.Thumbprint) -Force -ErrorAction SilentlyContinue }
        if ($createdCertificate) { Remove-Item ('Cert:\LocalMachine\My\' + $certificate.Thumbprint) -Force -ErrorAction SilentlyContinue }
    }
}
