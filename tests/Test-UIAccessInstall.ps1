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
foreach ($name in @('HugoLaunchTool-UIAccess.exe', 'Install-UIAccess.ps1', '双击安装.cmd', '使用说明.txt', 'HugoLaunchTool.md', 'LICENSE', 'LICENSE-WinUtils')) {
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

# This test changes certificate trust only on an explicitly selected disposable Windows test machine.
$result = $null
try {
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
    if ((Invoke-SetupBatch $batch) -ne 0) { throw 'Double-click entry script failed.' }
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
