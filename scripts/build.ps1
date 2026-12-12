param(
    [ValidateSet("Release", "Debug", "RelWithDebInfo")]
    [string]$Config = "RelWithDebInfo"
)

$ErrorActionPreference = "Stop"
$projectRoot = Resolve-Path (Join-Path $PSScriptRoot "..")

$vsDevCmd = "C:\Program Files\Microsoft Visual Studio\18\Insiders\Common7\Tools\VsDevCmd.bat"
$cmakeExe = "C:\Program Files\CMake\bin\cmake.exe"
if (-not (Test-Path $cmakeExe)) {
    $cmakeExe = "C:\Users\vezinduna\AppData\Local\Programs\cpp-toolchain\cmake-4.5.1-windows-x86_64\bin\cmake.exe"
}
$ninjaExe = "C:\Program Files\Microsoft Visual Studio\18\Insiders\Common7\IDE\CommonExtensions\Microsoft\CMake\Ninja\ninja.exe"

$buildDir = Join-Path $projectRoot "build"

$cmd = "`"$vsDevCmd`" -arch=x64 -host_arch=x64 && `"$cmakeExe`" -S `"$projectRoot`" -B `"$buildDir`" -G Ninja -DCMAKE_MAKE_PROGRAM=`"$ninjaExe`" -DCMAKE_BUILD_TYPE=$Config && `"$cmakeExe`" --build `"$buildDir`" --parallel"
cmd.exe /c $cmd
if ($LASTEXITCODE -ne 0) {
    exit $LASTEXITCODE
}
Write-Output "Build succeeded: $buildDir\MSIAppMirror.exe"
