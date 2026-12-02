[CmdletBinding(SupportsShouldProcess = $true)]
param(
    [string]$ExecutablePath = (Join-Path $PSScriptRoot 'HugoLaunchTool-UIAccess.exe'),
    [switch]$TrustLocalCertificate,
    [switch]$Launch
)

$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest
$source = (Resolve-Path -LiteralPath $ExecutablePath).ProviderPath
$image = [IO.File]::ReadAllBytes($source)
if ($image.Length -lt 64 -or $image[0] -ne 0x4d -or $image[1] -ne 0x5a) { throw 'The input is not a Windows executable.' }
$peOffset = [BitConverter]::ToInt32($image, 0x3c)
if ($peOffset -lt 0 -or $peOffset + 6 -gt $image.Length -or [BitConverter]::ToUInt32($image, $peOffset) -ne 0x4550) { throw 'Invalid PE header.' }
$machine = [BitConverter]::ToUInt16($image, $peOffset + 4)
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
if (-not $PSCmdlet.ShouldProcess($installed, 'Sign and install the UIAccess application')) { return }

$identity = [Security.Principal.WindowsIdentity]::GetCurrent()
$principal = New-Object Security.Principal.WindowsPrincipal($identity)
if (-not $principal.IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)) {
    $arguments = '-NoProfile -ExecutionPolicy Bypass -File "' + $PSCommandPath + '" -ExecutablePath "' + $source + '"'
    if ($TrustLocalCertificate) { $arguments += ' -TrustLocalCertificate' }
    if ($Launch) { $arguments += ' -Launch' }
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

$subject = 'CN=HugoLaunchTool Local UIAccess Signing'
$certificate = Get-ChildItem Cert:\LocalMachine\My | Where-Object {
    $_.Subject -eq $subject -and $_.HasPrivateKey -and $_.NotAfter -gt (Get-Date).AddDays(1) -and
    (@($_.Extensions | Where-Object { $_.Oid.Value -eq '2.5.29.37' } | ForEach-Object { $_.EnhancedKeyUsages } | ForEach-Object { $_.Value }) -contains '1.3.6.1.5.5.7.3.3')
} | Sort-Object NotAfter -Descending | Select-Object -First 1
$alreadyTrusted = $certificate -and (Test-Path ('Cert:\LocalMachine\Root\' + $certificate.Thumbprint))
if (-not $alreadyTrusted -and -not $TrustLocalCertificate) {
    $consent = 'This will generate or reuse a LOCAL, non-exportable code-signing key, trust its public certificate on THIS computer, and install HugoLaunchTool in Program Files. No private key is uploaded or included in the package. Continue?'
    if (-not $PSCmdlet.ShouldContinue($consent, 'Enable UIAccess on this computer')) { throw 'Installation cancelled before changing certificate trust.' }
}

$createdCertificate = $false
$addedTrust = $false
$installedSuccessfully = $false
$staged = $null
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
    Copy-Item -LiteralPath $source -Destination $staged
    $signature = Set-AuthenticodeSignature -LiteralPath $staged -Certificate $certificate -HashAlgorithm SHA256
    if ($signature.Status -ne 'Valid' -or (Get-AuthenticodeSignature -LiteralPath $staged).Status -ne 'Valid') { throw "Signature validation failed: $($signature.StatusMessage)" }
    Move-Item -LiteralPath $staged -Destination $installed -Force
    $staged = $null
    $installedSuccessfully = $true
    foreach ($name in @('LICENSE', 'LICENSE-WinUtils', 'HugoLaunchTool.md')) {
        $file = Join-Path $PSScriptRoot $name
        if (Test-Path -LiteralPath $file) { Copy-Item -LiteralPath $file -Destination $destination -Force }
    }
    Write-Host "Installed: $installed"
    Write-Host "Local certificate thumbprint: $($certificate.Thumbprint)"
    Write-Host 'Private key: non-exportable, stored only in the local machine certificate store.'
    if ($Launch) { Start-Process -FilePath $installed -ArgumentList '--gui' | Out-Null }
    [pscustomobject]@{ ExecutablePath = $installed; CertificateThumbprint = $certificate.Thumbprint; CertificateCreated = $createdCertificate; TrustAdded = $addedTrust }
} finally {
    if ($staged -and (Test-Path -LiteralPath $staged)) { Remove-Item -LiteralPath $staged -Force }
    if (-not $installedSuccessfully -and $certificate) {
        if ($addedTrust) { Remove-Item ('Cert:\LocalMachine\Root\' + $certificate.Thumbprint) -Force -ErrorAction SilentlyContinue }
        if ($createdCertificate) { Remove-Item ('Cert:\LocalMachine\My\' + $certificate.Thumbprint) -Force -ErrorAction SilentlyContinue }
    }
}
