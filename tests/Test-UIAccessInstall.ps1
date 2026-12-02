[CmdletBinding()]
param([ValidateSet('x64','Win32')][string]$Platform = 'x64')
$ErrorActionPreference = 'Stop'
$root = Split-Path $PSScriptRoot
$portable = (Resolve-Path (Join-Path $root "build/$Platform/Release/HugoLaunchTool.exe")).Path
$variant = (Resolve-Path (Join-Path $root "build/$Platform/UIAccess/Release/HugoLaunchTool-UIAccess.exe")).Path
$tests = (Resolve-Path (Join-Path $root "build/tests/$Platform/FloatingBallUiTests.exe")).Path
$install = Join-Path $root 'Install-UIAccess.ps1'

# This test changes certificate trust only on an explicitly selected disposable Windows test machine.
$result = $null
try {
    $rejected = $false
    try { & $install -ExecutablePath $portable -TrustLocalCertificate -Confirm:$false | Out-Null }
    catch { $rejected = $_.Exception.Message.Contains('build.ps1 -UIAccess') }
    if (-not $rejected) { throw 'Installer did not reject the ordinary, non-UIAccess executable.' }
    $result = & $install -ExecutablePath $variant -TrustLocalCertificate -Confirm:$false
    if (-not $result.ExecutablePath -or (Get-AuthenticodeSignature $result.ExecutablePath).Status -ne 'Valid') { throw 'Installed signature is not valid.' }
    & $tests $result.ExecutablePath --require-uiaccess
    if ($LASTEXITCODE -ne 0) { throw 'Windows did not grant UIAccess or signed GUI tests failed.' }
    & $tests $portable --handoff $result.ExecutablePath
    if ($LASTEXITCODE -ne 0) { throw 'UIAccess restart handoff failed.' }
    if (@(Get-ChildItem (Split-Path $result.ExecutablePath) -Filter '*.log' -File).Count) { throw 'UIAccess application created a log file.' }
    Write-Host 'PASS: local signing, protected installation, actual UIAccess token and restart handoff.'
} finally {
    if ($result) {
        Remove-Item -LiteralPath (Split-Path $result.ExecutablePath) -Recurse -Force -ErrorAction Continue
        if ($result.TrustAdded) { Remove-Item ('Cert:\LocalMachine\Root\' + $result.CertificateThumbprint) -Force -ErrorAction Continue }
        if ($result.CertificateCreated) { Remove-Item ('Cert:\LocalMachine\My\' + $result.CertificateThumbprint) -Force -ErrorAction Continue }
    }
}
