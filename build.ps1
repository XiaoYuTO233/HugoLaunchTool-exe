[CmdletBinding()]
param(
    [ValidateSet('x64', 'Win32')]
    [string]$Platform = 'x64',
    [switch]$UIAccess
)

$ErrorActionPreference = 'Stop'

$msbuild = $null
$programFiles = [Environment]::GetEnvironmentVariable('ProgramFiles(x86)')
if ($programFiles) {
    $vswhere = Join-Path $programFiles 'Microsoft Visual Studio\Installer\vswhere.exe'
    if (Test-Path -LiteralPath $vswhere) {
        $searchArgs = @(
            '-latest', '-products', '*', '-version', '[17.0,)',
            '-requires', 'Microsoft.Component.MSBuild', 'Microsoft.VisualStudio.Component.VC.Tools.x86.x64',
            '-find', 'MSBuild\Current\Bin\MSBuild.exe'
        )
        $msbuild = & $vswhere @searchArgs | Select-Object -First 1
    }
}
if (-not $msbuild) {
    $installed = Get-Command MSBuild.exe -CommandType Application -ErrorAction SilentlyContinue
    if ($installed) { $msbuild = $installed.Source }
}
if (-not $msbuild) {
    throw 'Install Visual Studio 2022 or Build Tools with the C++ desktop workload, MSVC v143 and a Windows SDK.'
}

$project = Join-Path $PSScriptRoot 'src/HugoLaunchTool/HugoLaunchTool.vcxproj'
$standardBuildArgs = @($project, '/m', '/t:Build', '/p:Configuration=Release', "/p:Platform=$Platform")
$buildArgs = $standardBuildArgs
if ($UIAccess) { $buildArgs = $standardBuildArgs + '/p:UiAccessBuild=true' }
& $msbuild @buildArgs
$buildExit = $LASTEXITCODE
if ($buildExit -ne 0) {
    throw "MSBuild failed (exit code $buildExit)."
}

$variant = if ($UIAccess) { 'UIAccess/' } else { '' }
$programName = if ($UIAccess) { 'HugoLaunchTool-UIAccess' } else { 'HugoLaunchTool' }
$executable = Join-Path $PSScriptRoot "build/$Platform/${variant}Release/$programName.exe"
$packageInputs = @(
    $executable
    (Join-Path $PSScriptRoot 'LICENSE')
    (Join-Path $PSScriptRoot 'third_party/WinUtils/LICENSE-WinUtils')
    (Join-Path $PSScriptRoot 'docs/HugoLaunchTool.md')
)
if ($UIAccess) {
    & $msbuild @standardBuildArgs
    if ($LASTEXITCODE -ne 0) { throw "MSBuild failed for the login launcher (exit code $LASTEXITCODE)." }
    $launcher = Join-Path (Split-Path $executable) 'HugoLaunchTool-Login.exe'
    Copy-Item -LiteralPath (Join-Path $PSScriptRoot "build/$Platform/Release/HugoLaunchTool.exe") -Destination $launcher -Force
    $packageInputs += @(
        $launcher
        (Join-Path $PSScriptRoot 'Install-UIAccess.ps1')
        (Join-Path $PSScriptRoot 'setup/双击安装.cmd')
        (Join-Path $PSScriptRoot 'setup/使用说明.txt')
    )
}
foreach ($path in $packageInputs) {
    if (-not (Test-Path -LiteralPath $path -PathType Leaf)) {
        throw "Packaging input is missing: $path"
    }
}

$dist = Join-Path $PSScriptRoot 'dist'
New-Item -ItemType Directory -Path $dist -Force | Out-Null
$archive = Join-Path $dist "$programName-$Platform.zip"
$tempArchive = Join-Path $dist ("HugoLaunchTool-" + [guid]::NewGuid() + ".zip")
try {
    Compress-Archive -LiteralPath $packageInputs -DestinationPath $tempArchive
    Move-Item -LiteralPath $tempArchive -Destination $archive -Force
}
finally {
    if (Test-Path -LiteralPath $tempArchive) {
        Remove-Item -LiteralPath $tempArchive -Force
    }
}

Write-Host "Package: $archive"
