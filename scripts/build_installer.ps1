param(
    [switch]$SkipBuild
)

$ErrorActionPreference = "Stop"
$projectRoot = (Resolve-Path (Join-Path $PSScriptRoot "..")).Path
$version = (Get-Content (Join-Path $projectRoot "VERSION") -Raw).Trim()
if ($version -notmatch '^\d+\.\d+\.\d+$') {
    throw "Invalid SemVer in VERSION: '$version'"
}

$releaseDir = Join-Path $projectRoot "build\release"
$installerOutDir = Join-Path $projectRoot "build\installer"
$issPath = Join-Path $projectRoot "installer\MSIAppMirror.iss"

if (-not $SkipBuild) {
    $vsDevCmd = "C:\Program Files\Microsoft Visual Studio\18\Insiders\Common7\Tools\VsDevCmd.bat"
    $cmakeExe = "C:\Program Files\CMake\bin\cmake.exe"
    if (-not (Test-Path $cmakeExe)) {
        $cmakeExe = "C:\Users\vezinduna\AppData\Local\Programs\cpp-toolchain\cmake-4.5.1-windows-x86_64\bin\cmake.exe"
    }
    if (-not (Test-Path $cmakeExe)) {
        $cmakeExe = (Get-Command cmake -ErrorAction Stop).Source
    }
    $ninjaExe = "C:\Program Files\Microsoft Visual Studio\18\Insiders\Common7\IDE\CommonExtensions\Microsoft\CMake\Ninja\ninja.exe"
    if (-not (Test-Path $ninjaExe)) {
        $ninjaExe = (Get-Command ninja -ErrorAction Stop).Source
    }

    Write-Host "Building MSI App Mirror v$version (Release) into $releaseDir..."
    $cmd = "`"$vsDevCmd`" -arch=x64 -host_arch=x64 && `"$cmakeExe`" -S `"$projectRoot`" -B `"$releaseDir`" -G Ninja -DCMAKE_MAKE_PROGRAM=`"$ninjaExe`" -DCMAKE_BUILD_TYPE=Release && `"$cmakeExe`" --build `"$releaseDir`" --parallel"
    cmd.exe /c $cmd
    if ($LASTEXITCODE -ne 0) {
        throw "Release build failed with exit code $LASTEXITCODE"
    }
}

$requiredFiles = @(
    (Join-Path $releaseDir "MSIAppMirror.exe"),
    (Join-Path $releaseDir "WebView2Loader.dll"),
    (Join-Path $releaseDir "scrcpy-server"),
    (Join-Path $projectRoot "ui\index.html"),
    (Join-Path $projectRoot "resources\app.ico"),
    (Join-Path $projectRoot "server\src\com\genymobile\scrcpy\Server.java")
)
foreach ($f in $requiredFiles) {
    if (-not (Test-Path $f)) {
        throw "Missing required installer payload: $f"
    }
}

function Find-Iscc {
    $candidates = @(
        (Get-Command iscc -ErrorAction SilentlyContinue | Select-Object -ExpandProperty Source),
        "C:\Program Files (x86)\Inno Setup 6\ISCC.exe",
        "C:\Program Files\Inno Setup 6\ISCC.exe",
        (Join-Path $env:LOCALAPPDATA "Programs\Inno Setup 6\ISCC.exe")
    )
    foreach ($c in $candidates) {
        if ($c -and (Test-Path $c)) {
            return $c
        }
    }
    return $null
}

$isccExe = Find-Iscc
if (-not $isccExe) {
    Write-Host "Inno Setup 6 not found. Installing JRSoftware.InnoSetup via winget..."
    winget install --id JRSoftware.InnoSetup --silent --accept-package-agreements --accept-source-agreements
    $isccExe = Find-Iscc
    if (-not $isccExe) {
        throw "Failed to locate ISCC.exe after installing JRSoftware.InnoSetup."
    }
}

New-Item -ItemType Directory -Path $installerOutDir -Force | Out-Null

Write-Host "Compiling installer with ISCC: $isccExe"
& $isccExe "/DMyAppVersion=$version" "/DProjectRoot=$projectRoot" "/DBuildDir=$releaseDir" $issPath
if ($LASTEXITCODE -ne 0) {
    throw "ISCC failed with exit code $LASTEXITCODE"
}

$outputExe = Join-Path $installerOutDir "MSIAppMirror-Setup-$version-x64.exe"
if (-not (Test-Path $outputExe)) {
    throw "Expected installer not found: $outputExe"
}

$sizeMb = [math]::Round((Get-Item $outputExe).Length / 1MB, 2)
Write-Host "Installer created: $outputExe ($sizeMb MB)"
