[CmdletBinding()]
param([ValidateSet('x64','Win32')][string]$Platform = 'x64')
$ErrorActionPreference = 'Stop'
$root = Split-Path $PSScriptRoot
$portable = (Resolve-Path (Join-Path $root "build/$Platform/Release/HugoLaunchTool.exe")).Path
$tests = (Resolve-Path (Join-Path $root "build/tests/$Platform/FloatingBallUiTests.exe")).Path
$package = Join-Path $root "dist/HugoLaunchTool-UIAccess-$Platform.zip"
$extracted = Join-Path ([IO.Path]::GetTempPath()) ('Hugo 安装测试 & 空格 ' + [guid]::NewGuid())
Expand-Archive -LiteralPath $package -DestinationPath $extracted
$install = Join-Path $extracted 'Install-UIAccess.ps1'
$batch = Join-Path $extracted '双击安装.cmd'
foreach ($name in @('HugoLaunchTool-UIAccess.exe', 'HugoLaunchTool-Login.exe', 'Install-UIAccess.ps1', '双击安装.cmd', '使用说明.txt', 'HugoLaunchTool.md', 'LICENSE', 'LICENSE-WinUtils')) {
    if (-not (Test-Path -LiteralPath (Join-Path $extracted $name))) { throw "Package is missing $name" }
}
if (@(Get-ChildItem -LiteralPath $extracted -File | Where-Object Extension -in @('.pfx','.p12','.key','.cer','.log')).Count) { throw 'Package contains a key, certificate or log file.' }

Add-Type -TypeDefinition @'
using System;
using System.Runtime.InteropServices;
public static class SetupTokenTest {
    [DllImport("kernel32", SetLastError=true)] static extern IntPtr OpenProcess(uint access, bool inherit, int id);
    [DllImport("advapi32", SetLastError=true)] static extern bool OpenProcessToken(IntPtr process, uint access, out IntPtr token);
    [DllImport("advapi32", SetLastError=true)] static extern bool GetTokenInformation(IntPtr token, int kind, out uint value, uint size, out uint returned);
    [DllImport("kernel32")] static extern bool CloseHandle(IntPtr handle);
    public static bool HasUIAccess(int id) {
        IntPtr process = OpenProcess(0x1000, false, id), token = IntPtr.Zero;
        try {
            uint value, returned;
            return process != IntPtr.Zero && OpenProcessToken(process, 8, out token) && GetTokenInformation(token, 26, out value, 4, out returned) && value != 0;
        } finally { if (token != IntPtr.Zero) CloseHandle(token); if (process != IntPtr.Zero) CloseHandle(process); }
    }
}
'@

function Invoke-SetupBatch([string]$Path) {
    $start = New-Object System.Diagnostics.ProcessStartInfo
    $start.FileName = $env:ComSpec
    $start.Arguments = '/d /s /c ""' + $Path + '" <nul"'
    $start.UseShellExecute = $false
    $process = [System.Diagnostics.Process]::Start($start)
    try {
        if (-not $process.WaitForExit(60000)) { $process.Kill(); throw 'One-click setup did not finish within one minute.' }
        return $process.ExitCode
    } finally { $process.Dispose() }
}

function Get-InstalledProcess([string]$Path) {
    return @(Get-Process -Name HugoLaunchTool -ErrorAction SilentlyContinue | Where-Object { $_.Path -eq $Path })
}

function Get-TaskUserSid([string]$Account) {
    if ($Account -like 'S-1-*') { return $Account }
    return (New-Object Security.Principal.NTAccount($Account)).Translate([Security.Principal.SecurityIdentifier]).Value
}

function Confirm-LoginTask([string]$Name, [string]$Sid, [string]$Executable) {
    $xml = [xml](Export-ScheduledTask -TaskName $Name -TaskPath '\')
    $task = $xml.Task
    $principal = $task.Principals.Principal
    $trigger = $task.Triggers.LogonTrigger
    $action = $task.Actions.Exec
    if ((Get-TaskUserSid $principal.UserId) -ne $Sid -or
        $principal.LogonType -ne 'InteractiveToken' -or $principal.RunLevel -ne 'HighestAvailable' -or
        (Get-TaskUserSid $trigger.UserId) -ne $Sid) {
        throw 'Login task requires the target account, interactive logon and highest privileges.'
    }
    $directory = Split-Path $Executable
    $launcher = Join-Path $directory 'HugoLaunchTool-Login.exe'
    if ($action.Command -ne $launcher -or $action.Arguments -ne '--start-login-panel' -or
        $action.WorkingDirectory -ne $directory -or (Get-AuthenticodeSignature $launcher).Status -ne 'Valid') {
        throw 'Login task action does not point to the signed login launcher.'
    }
    if ($task.Settings.ExecutionTimeLimit -ne 'PT0S' -or $task.Settings.MultipleInstancesPolicy -ne 'IgnoreNew' -or
        $task.Settings.DisallowStartIfOnBatteries -ne 'false' -or $task.Settings.StopIfGoingOnBatteries -ne 'false') {
        throw 'Login task settings do not permit long-running use on battery.'
    }
}

function Invoke-LoginTaskCommand([string]$Argument, [string]$FilePath = $portable) {
    $start = New-Object System.Diagnostics.ProcessStartInfo
    $start.FileName = $FilePath
    $start.Arguments = $Argument
    $start.UseShellExecute = $false
    $process = [System.Diagnostics.Process]::Start($start)
    try {
        if (-not $process.WaitForExit(15000)) { $process.Kill(); throw 'Login task command timed out.' }
        return $process.ExitCode
    } finally { $process.Dispose() }
}

function Wait-LoginTaskReady([string]$Name) {
    $until = (Get-Date).AddSeconds(10)
    do {
        $state = (Get-ScheduledTask -TaskName $Name -TaskPath '\').State
        if ($state -eq 'Ready') { return }
        Start-Sleep -Milliseconds 100
    } while ((Get-Date) -lt $until)
    throw "The scheduled launch did not end cleanly (state $state)."
}

function Test-DamagedLoginSignature([string]$Name, [string]$Sid, [string]$Executable) {
    $launcher = Join-Path (Split-Path $Executable) 'HugoLaunchTool-Login.exe'
    $definition = Export-ScheduledTask -TaskName $Name -TaskPath '\'
    $original = [IO.File]::ReadAllBytes($Executable)
    $changed = [byte[]]$original.Clone()
    # A COFF timestamp byte is covered by Authenticode and can change without damaging PE structure.
    $timestamp = [BitConverter]::ToInt32($changed, 0x3c) + 8
    if ($timestamp -lt 64 -or $timestamp -ge $changed.Length) { throw 'Invalid signed PE test fixture.' }
    $changed[$timestamp] = [byte]($changed[$timestamp] -bxor 1)
    try {
        [IO.File]::WriteAllBytes($Executable, $changed)
        if ((Get-AuthenticodeSignature -LiteralPath $Executable).Status -ne 'HashMismatch') {
            throw 'The test did not invalidate the signed panel.'
        }
        & $tests $portable --expect-login-repair
        if ($LASTEXITCODE -ne 0) { throw 'The panel failed to report the invalid installed signature.' }
        $enableResult = Invoke-LoginTaskCommand "--startup-task=enable:$Sid"
        $launchResult = Invoke-LoginTaskCommand '--start-login-panel' $launcher
        $badDigest = -2146869232
        if ($enableResult -ne $badDigest -or $launchResult -ne $badDigest -or (Get-InstalledProcess $Executable)) {
            throw "A damaged signature was not rejected (enable=$enableResult, launch=$launchResult)."
        }
        if ((Export-ScheduledTask -TaskName $Name -TaskPath '\') -ne $definition) {
            throw 'A failed signature check changed the existing task definition.'
        }
        Write-Host 'PASS: damaged panel signature is reported, prevents launch and leaves the existing task intact.'
    } finally {
        [IO.File]::WriteAllBytes($Executable, $original)
    }
    Confirm-LoginTask $Name $Sid $Executable
}

$runKey = 'HKCU:\Software\Microsoft\Windows\CurrentVersion\Run'
$loginSid = [Security.Principal.WindowsIdentity]::GetCurrent().User.Value
$loginTaskName = "HugoLaunchTool-$loginSid"
$savedLegacyCommand = '"' + $portable + '" --gui'
$unrelatedRunValue = 'HugoLaunchTool.Test.' + [guid]::NewGuid()
$migrationFixture = $false

function Read-RunValue([string]$Name) {
    if (-not (Test-Path -LiteralPath $runKey)) { return $null }
    $key = Get-Item -LiteralPath $runKey
    try { return $key.GetValue($Name, $null, [Microsoft.Win32.RegistryValueOptions]::DoNotExpandEnvironmentNames) }
    finally { $key.Dispose() }
}

function Test-MigrationRollback {
    if ($env:GITHUB_ACTIONS -ne 'true') { return }
    $access = [Security.AccessControl.RegistryRights]::ReadPermissions -bor [Security.AccessControl.RegistryRights]::ChangePermissions
    $key = [Microsoft.Win32.Registry]::CurrentUser.OpenSubKey(
        $runKey.Substring(6), [Microsoft.Win32.RegistryKeyPermissionCheck]::ReadWriteSubTree, $access)
    if (-not $key) { throw 'Could not open the test Run key for ACL changes.' }
    try {
        $sections = [Security.AccessControl.AccessControlSections]::Access
        $originalAcl = $key.GetAccessControl($sections).GetSecurityDescriptorBinaryForm()
        $blockedAcl = $key.GetAccessControl($sections)
        $principal = [Security.Principal.SecurityIdentifier]::new($loginSid)
        $deny = [Security.AccessControl.RegistryAccessRule]::new(
            $principal, [Security.AccessControl.RegistryRights]::SetValue, [Security.AccessControl.AccessControlType]::Deny)
        $blockedAcl.AddAccessRule($deny)
        try {
            $key.SetAccessControl($blockedAcl)
            $errorCode = Invoke-LoginTaskCommand "--startup-task=enable:$loginSid"
            if ($errorCode -ne 5 -or (Read-RunValue 'HugoLaunchTool') -ne $savedLegacyCommand -or
                (Get-ScheduledTask -TaskName $loginTaskName -TaskPath '\' -ErrorAction SilentlyContinue)) {
                throw "Migration did not roll back after denial deleting the old Run value (exit code $errorCode)."
            }
            Write-Host 'PASS: a failed legacy deletion rolls back the new task and preserves the old command.'
        } finally {
            $restoreAcl = $key.GetAccessControl($sections)
            $restoreAcl.SetSecurityDescriptorBinaryForm($originalAcl, $sections)
            $key.SetAccessControl($restoreAcl)
        }
    } finally { $key.Dispose() }
}

function Test-LoginTask([string]$Executable) {
    $sid = [Security.Principal.WindowsIdentity]::GetCurrent().User.Value
    $name = "HugoLaunchTool-$sid"
    if (Get-ScheduledTask -TaskName $name -TaskPath '\' -ErrorAction SilentlyContinue) {
        throw 'Login task test requires a disposable account without an existing HugoLaunchTool task.'
    }
    try {
        & $tests $portable --login-task $Executable
        if ($LASTEXITCODE -ne 0) { throw 'Portable and installed panel task controls failed.' }
        Confirm-LoginTask $name $sid $Executable
        if ((Invoke-LoginTaskCommand '--startup-task=disable:S-1-0-0') -ne 1307 -or
            (Get-ScheduledTask -TaskName $name -TaskPath '\').State -eq 'Disabled') {
            throw 'The login task helper accepted a request for another user.'
        }

        $changedAction = New-ScheduledTaskAction -Execute $Executable -Argument '--gui' -WorkingDirectory (Split-Path $Executable)
        Set-ScheduledTask -TaskName $name -TaskPath '\' -Action $changedAction | Out-Null
        & $tests $portable --repair-login-task
        if ($LASTEXITCODE -ne 0) { throw 'Repairing a changed task action failed.' }
        Confirm-LoginTask $name $sid $Executable

        foreach ($mode in @('--scheduled-login', '--scheduled-login-with-lock')) {
            & $tests $Executable $mode $name
            if ($LASTEXITCODE -ne 0) {
                $lastResult = (Get-ScheduledTaskInfo -TaskName $name -TaskPath '\').LastTaskResult
                throw "Scheduled tray UI test failed ($mode, LastTaskResult=$lastResult)."
            }
            Wait-LoginTaskReady $name
        }
        Test-DamagedLoginSignature $name $sid $Executable
        if ($env:GITHUB_STEP_SUMMARY) {
            Add-Content -LiteralPath $env:GITHUB_STEP_SUMMARY -Value "Scheduled on-demand UI tests ($Platform): administrator and UIAccess tokens, interactive session, silent panel and simulated lock transitions. A damaged panel signature was rejected."
        }

        $removeResult = Invoke-LoginTaskCommand "--startup-task=remove:$sid"
        if ($removeResult -ne 0) { throw "Removing the login task failed (exit code $removeResult)." }
        $until = (Get-Date).AddSeconds(5)
        do {
            $remaining = Get-ScheduledTask -TaskName $name -TaskPath '\' -ErrorAction SilentlyContinue
            if (-not $remaining) { break }
            Start-Sleep -Milliseconds 100
        } while ((Get-Date) -lt $until)
        if ($remaining) { throw 'The login task is still present after removal.' }
        Write-Host 'PASS: login task registration, validation, disable/re-enable, repair, SID check and removal.'
    } finally {
        Stop-ScheduledTask -TaskName $name -TaskPath '\' -ErrorAction SilentlyContinue
        Get-InstalledProcess $Executable | Stop-Process -Force -ErrorAction SilentlyContinue
        Unregister-ScheduledTask -TaskName $name -TaskPath '\' -Confirm:$false -ErrorAction SilentlyContinue
    }
}

# This test changes certificate trust only on an explicitly selected disposable Windows test machine.
$result = $null
try {
    if ($null -ne (Read-RunValue 'HugoLaunchTool')) { throw 'Installation tests require a disposable account without a HugoLaunchTool Run value.' }
    $rejected = $false
    try { & $install -ExecutablePath $portable -TrustLocalCertificate -Confirm:$false | Out-Null }
    catch { $rejected = $_.Exception.Message.Contains('build.ps1 -UIAccess') }
    if (-not $rejected) { throw 'Installer did not reject the ordinary, non-UIAccess executable.' }
    $result = & $install -TrustLocalCertificate -CreateShortcuts -Confirm:$false
    if (-not $result.ExecutablePath -or (Get-AuthenticodeSignature $result.ExecutablePath).Status -ne 'Valid') { throw 'Installed signature is not valid.' }
    if ($result.ShortcutPaths.Count -ne 2) { throw 'Desktop and Start Menu shortcuts were not both created.' }
    $shell = New-Object -ComObject WScript.Shell
    try {
        foreach ($path in $result.ShortcutPaths) {
            if (-not (Test-Path -LiteralPath $path)) { throw "Shortcut is missing: $path" }
            $link = $shell.CreateShortcut($path)
            try {
                if ($link.TargetPath -ne $result.ExecutablePath -or $link.Arguments -ne '--gui' -or $link.WorkingDirectory -ne (Split-Path $result.ExecutablePath)) { throw 'Shortcut does not point to the signed installed program.' }
            } finally { [void][Runtime.InteropServices.Marshal]::FinalReleaseComObject($link) }
        }
    } finally { [void][Runtime.InteropServices.Marshal]::FinalReleaseComObject($shell) }
    & $tests $result.ShortcutPaths[0] --require-uiaccess
    if ($LASTEXITCODE -ne 0) { throw 'Windows did not grant UIAccess when launched from the desktop shortcut, or signed GUI tests failed.' }
    & $tests $portable --handoff $result.ExecutablePath
    if ($LASTEXITCODE -ne 0) { throw 'UIAccess restart handoff failed.' }
    Test-LoginTask $result.ExecutablePath
    if (-not (Test-Path -LiteralPath $runKey)) { New-Item -Path $runKey | Out-Null }
    $migrationFixture = $true
    New-ItemProperty -LiteralPath $runKey -Name HugoLaunchTool -Value $savedLegacyCommand -PropertyType String -Force | Out-Null
    New-ItemProperty -LiteralPath $runKey -Name $unrelatedRunValue -Value 'unchanged' -PropertyType String -Force | Out-Null
    $differentAccount = & $install -TrustLocalCertificate -ConfigureLoginStartup -LoginUserSid 'S-1-0-0' -Confirm:$false
    if ($differentAccount.LoginStartupStatus -ne 'DifferentAccount' -or (Read-RunValue 'HugoLaunchTool') -ne $savedLegacyCommand -or
        (Get-ScheduledTask -TaskName $loginTaskName -TaskPath '\' -ErrorAction SilentlyContinue)) {
        throw 'A different authorization SID changed login task or legacy Run state.'
    }
    Test-MigrationRollback
    if ((Invoke-SetupBatch $batch) -ne 0) { throw 'Double-click entry script failed.' }
    Confirm-LoginTask $loginTaskName $loginSid $result.ExecutablePath
    if ($null -ne (Read-RunValue 'HugoLaunchTool') -or (Read-RunValue $unrelatedRunValue) -ne 'unchanged') {
        throw 'One-click setup did not migrate only its own Run value.'
    }
    $started = @()
    $deadline = (Get-Date).AddSeconds(15)
    do {
        $started = @(Get-InstalledProcess $result.ExecutablePath | Where-Object { $_.MainWindowHandle -ne 0 })
        if ($started.Count) { break }
        Start-Sleep -Milliseconds 100
    } while ((Get-Date) -lt $deadline)
    if ($started.Count -ne 1 -or -not [SetupTokenTest]::HasUIAccess($started[0].Id)) { throw 'One-click entry did not launch exactly one real UIAccess application.' }
    $started | Stop-Process -Force
    $started | Wait-Process -ErrorAction SilentlyContinue
    New-ItemProperty -LiteralPath $runKey -Name HugoLaunchTool -Value $savedLegacyCommand -PropertyType String -Force | Out-Null
    & $tests $portable --disable-legacy-login
    if ($LASTEXITCODE -ne 0 -or $null -ne (Read-RunValue 'HugoLaunchTool')) {
        throw 'Disabling from the panel left a legacy Run value.'
    }
    $changedAction = New-ScheduledTaskAction -Execute $portable -Argument '--gui' -WorkingDirectory (Split-Path $portable)
    Set-ScheduledTask -TaskName $loginTaskName -TaskPath '\' -Action $changedAction | Out-Null
    $reinstalled = & $install -TrustLocalCertificate -ConfigureLoginStartup -Confirm:$false
    if ($reinstalled.LoginStartupStatus -ne 'Verified' -or
        (Get-ScheduledTask -TaskName $loginTaskName -TaskPath '\').State -ne 'Disabled' -or
        (Read-RunValue $unrelatedRunValue) -ne 'unchanged') {
        throw 'Repeat install failed to preserve the disabled task and unrelated Run value.'
    }
    Confirm-LoginTask $loginTaskName $loginSid $result.ExecutablePath
    Write-Host 'PASS: installer account binding, one-click migration and disabled preference across updates.'
    $certificates = @(Get-ChildItem Cert:\LocalMachine\My | Where-Object Subject -eq 'CN=HugoLaunchTool Local UIAccess Signing')
    if ($certificates.Count -ne 1 -or $certificates[0].Thumbprint -ne $result.CertificateThumbprint) { throw 'Repeated setup failed to reuse the existing certificate.' }
    $missing = Join-Path $extracted 'incomplete package'
    New-Item -ItemType Directory -Path $missing | Out-Null
    $missingBatch = Join-Path $missing '双击安装.cmd'
    Copy-Item -LiteralPath $batch -Destination $missingBatch
    if ((Invoke-SetupBatch $missingBatch) -eq 0) { throw 'Incomplete package was reported as successfully installed.' }
    if (@(Get-ChildItem (Split-Path $result.ExecutablePath) -Filter '*.log' -File).Count) { throw 'UIAccess application created a log file.' }
    if (@(Get-ChildItem -LiteralPath $extracted -Recurse -Filter '*.log' -File).Count) { throw 'One-click setup created a log file.' }
    Write-Host 'PASS: extracted package, Chinese/spaced paths, desktop shortcut GUI, one-click setup and launch, certificate reuse, missing-file failure, actual UIAccess and restart handoff.'
} finally {
    if ($migrationFixture) {
        Unregister-ScheduledTask -TaskName $loginTaskName -TaskPath '\' -Confirm:$false -ErrorAction SilentlyContinue
        Remove-ItemProperty -LiteralPath $runKey -Name HugoLaunchTool -ErrorAction SilentlyContinue
        Remove-ItemProperty -LiteralPath $runKey -Name $unrelatedRunValue -ErrorAction SilentlyContinue
    }
    if ($result) {
        Get-InstalledProcess $result.ExecutablePath | Stop-Process -Force -ErrorAction Continue
        foreach ($path in $result.ShortcutPaths) { Remove-Item -LiteralPath $path -Force -ErrorAction Continue }
        Remove-Item -LiteralPath (Join-Path ([Environment]::GetFolderPath('CommonPrograms')) 'HugoLaunchTool') -Force -ErrorAction Continue
        Remove-Item -LiteralPath (Split-Path $result.ExecutablePath) -Recurse -Force -ErrorAction Continue
        if ($result.TrustAdded) { Remove-Item ('Cert:\LocalMachine\Root\' + $result.CertificateThumbprint) -Force -ErrorAction Continue }
        if ($result.CertificateCreated) { Remove-Item ('Cert:\LocalMachine\My\' + $result.CertificateThumbprint) -Force -ErrorAction Continue }
    }
    Remove-Item -LiteralPath $extracted -Recurse -Force -ErrorAction Continue
}
