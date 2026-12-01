$ErrorActionPreference = "Stop"

$root = Split-Path -Parent $PSScriptRoot
$buildDir = Join-Path $root "build"
$releaseBin = Join-Path $buildDir "bin\Release"
$distDir = Join-Path $root "dist\WeChat_PC_x"
$cmake = "C:\Program Files\Microsoft Visual Studio\18\Community\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe"

Write-Host "=== 1. Auditing patterns.json against Weixin.dll ===" -ForegroundColor Cyan
python (Join-Path $root "tools\analyze_weixin.py") --check-patterns (Join-Path $root "config\patterns.json")
if ($LASTEXITCODE -ne 0) { throw "Pattern audit failed." }

Write-Host "`n=== 2. Building C++ Core DLL & Launcher (x64 Release) ===" -ForegroundColor Cyan
if (-not (Test-Path (Join-Path $buildDir "CMakeCache.txt"))) {
    & $cmake -S $root -B $buildDir -A x64
}
& $cmake --build $buildDir --config Release
if ($LASTEXITCODE -ne 0) { throw "C++ build failed." }

Write-Host "`n=== 3. Building single-file xoHelper.exe (x64 self-contained) ===" -ForegroundColor Cyan
$singleDir = Join-Path $root "dist\single"
if (Test-Path $singleDir) { Remove-Item -Recurse -Force $singleDir }
dotnet publish (Join-Path $root "gui\WeChat_PC_x_GUI.csproj") -c Release -r win-x64 --self-contained true -p:PublishSingleFile=true -p:IncludeNativeLibrariesForSelfExtract=true -p:DebugType=None -p:DebugSymbols=false -o $singleDir
if ($LASTEXITCODE -ne 0) { throw "Single-file GUI build failed." }

Write-Host "`nSingle-file release ready at: $(Join-Path $singleDir 'xoHelper.exe')" -ForegroundColor Green
Get-ChildItem $singleDir | Select-Object Name, Length | Format-Table -AutoSize
