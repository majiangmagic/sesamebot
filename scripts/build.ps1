# SesameBot build script.
# Use the same compiler output encoding during CMake detection and Ninja builds.

param(
    [switch]$Clean,
    [string]$Config = 'Release',
    [Parameter(Mandatory = $true)]
    [Alias('OutputDirectory')]
    [ValidateNotNullOrEmpty()]
    [string]$BuildDirectory
)

$ErrorActionPreference = 'Stop'

$vsRoot = 'C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools'
$vcvars = Join-Path $vsRoot 'VC\Auxiliary\Build\vcvars64.bat'
$cmake = (Get-ChildItem (Join-Path $vsRoot 'Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe') -ErrorAction SilentlyContinue).FullName

if (-not (Test-Path $vcvars)) { throw "vcvars64.bat not found at $vcvars" }
if (-not $cmake) { throw 'cmake.exe not found inside BuildTools' }

# Force English compiler messages so Ninja can parse /showIncludes output.
$env:VSLANG = '1033'

$projectRoot = Split-Path -Parent $PSScriptRoot
$buildDir = $ExecutionContext.SessionState.Path.GetUnresolvedProviderPathFromPSPath($BuildDirectory)
$uiRoot = Join-Path $projectRoot 'ui'

Push-Location $uiRoot
try {
    npm.cmd ci --no-audit --no-fund
    if ($LASTEXITCODE -ne 0) { throw 'UI dependency installation failed' }
    npm.cmd run build
    if ($LASTEXITCODE -ne 0) { throw 'UI build failed' }
} finally {
    Pop-Location
}

$configureArgs = "-S `"$projectRoot`" -B `"$buildDir`" -G Ninja -DCMAKE_BUILD_TYPE=$Config -DSESAME_BUILD_CONSOLE_WINDOW=ON"
$buildArgs = "--build `"$buildDir`""

if ($Clean) { $buildArgs += ' --clean-first' }

$command = "chcp 65001 >nul && call `"$vcvars`" >nul 2>&1 && `"$cmake`" $configureArgs && `"$cmake`" $buildArgs"
Write-Output "building: $Config  clean=$Clean  directory=$buildDir"
cmd /d /v:off /c $command
if ($LASTEXITCODE -ne 0) {
    Write-Output "build failed with exit code $LASTEXITCODE"
    exit $LASTEXITCODE
}

Write-Output 'build succeeded'
$uiOutput = Join-Path $buildDir 'bin/ui'
New-Item -ItemType Directory -Path $uiOutput -Force | Out-Null
Copy-Item -Path (Join-Path $uiRoot 'dist/*') -Destination $uiOutput -Recurse -Force
Get-ChildItem (Join-Path $buildDir 'bin') -ErrorAction SilentlyContinue |
    Select-Object Name, Length | Format-Table -AutoSize
