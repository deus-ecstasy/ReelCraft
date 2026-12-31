# Builds ReelCraft and puts a ready-to-run copy in .\app
#   powershell -ExecutionPolicy Bypass -File build.ps1               # build + deploy
#   powershell -ExecutionPolicy Bypass -File build.ps1 -NoDeploy     # only compile
#   powershell -ExecutionPolicy Bypass -File build.ps1 -Tests        # compile, then run every test
#
# Needs Qt 6 (MinGW), GCC, CMake, Ninja and an FFmpeg "shared" SDK. By default they are taken from
# the toolchain folder MusicHub already uses; pass -Toolchain / -FFmpeg to use others.
param([switch]$NoDeploy, [switch]$Tests, [string]$Target = 'all', [string]$Toolchain, [string]$FFmpeg)
$ErrorActionPreference = 'Stop'

if (-not $Toolchain) {
    # Folders made by packaged apps in %LOCALAPPDATA% are really stored under Packages\...\LocalCache.
    $Toolchain = @("$env:LOCALAPPDATA\MusicHubBuild") + @(Get-ChildItem "$env:LOCALAPPDATA\Packages\Claude_*\LocalCache\Local\MusicHubBuild" -Directory -ErrorAction SilentlyContinue | ForEach-Object FullName) |
        Where-Object { Test-Path "$_\qt" } | Select-Object -First 1
}
if (-not $Toolchain) { throw 'Qt toolchain not found. Pass -Toolchain <folder holding qt\>.' }
if (-not $FFmpeg) { $FFmpeg = "$Toolchain\downloads\ffmpeg-shared\x\ffmpeg-master-latest-win64-gpl-shared" }
$qt    = "$Toolchain\qt\6.10.3\mingw_64"
$tools = "$Toolchain\qt\Tools"
$build = "$PSScriptRoot\build"
$app   = "$PSScriptRoot\app"
$env:Path = "$qt\bin;$tools\mingw1310_64\bin;$tools\CMake_64\bin;$tools\Ninja;$FFmpeg\bin;$env:Path"

if (-not (Test-Path "$build\build.ninja")) {
    cmake -S $PSScriptRoot -B $build -G Ninja -DCMAKE_BUILD_TYPE=Release "-DCMAKE_PREFIX_PATH=$qt" "-DFFMPEG_ROOT=$FFmpeg"
    if ($LASTEXITCODE) { throw 'configure failed' }
}
# Leave a few cores (and memory) for the rest of the PC.
$jobs = [Math]::Max(2, [Environment]::ProcessorCount - 4)
cmake --build $build --target $Target -j $jobs
if ($LASTEXITCODE) { throw 'build failed' }

if ($Tests) {
    # The test programs don't share anything, so they run side by side.
    $env:RC_FFMPEG = "$FFmpeg\bin"
    $runs = foreach ($t in 'model', 'media', 'render', 'export', 'ui') {
        $log = "$build\test_$t.log"
        [pscustomobject]@{ Name = $t; Log = $log; P = Start-Process "$build\test_$t.exe" -ArgumentList '-o', "`"$log,txt`"" -PassThru -NoNewWindow }
    }
    $bad = 0
    foreach ($r in $runs) {
        $null = $r.P.Handle     # keeps the exit code readable
        $r.P.WaitForExit()
        "{0,-8} {1}" -f $r.Name, (Get-Content $r.Log | Select-String '^Totals').Line
        if ($r.P.ExitCode) { $bad++; Get-Content $r.Log | Select-String 'FAIL!|Actual|Expected|Loc:' | ForEach-Object Line }
    }
    if ($bad) { throw "$bad test program(s) failed" }
}
if ($NoDeploy -or $Tests -or -not (Test-Path "$build\ReelCraft.exe")) { return }

# ---- deploy: exe + Qt + FFmpeg + compiler runtime
New-Item -ItemType Directory -Force $app | Out-Null
Copy-Item "$build\ReelCraft.exe", "$PSScriptRoot\assets\app.ico" $app -Force
& "$qt\bin\windeployqt.exe" --release --no-translations --no-system-d3d-compiler --no-opengl-sw "$app\ReelCraft.exe" | Out-Null
if ($LASTEXITCODE) { throw 'windeployqt failed' }
foreach ($d in 'libgcc_s_seh-1.dll', 'libstdc++-6.dll', 'libwinpthread-1.dll') { Copy-Item "$tools\mingw1310_64\bin\$d" $app -Force }
foreach ($d in 'avcodec', 'avformat', 'avfilter', 'avutil', 'swresample', 'swscale') { Copy-Item "$FFmpeg\bin\$d-*.dll" $app -Force }
Copy-Item "$FFmpeg\LICENSE.txt" "$app\FFmpeg-LICENSE.txt" -Force
Copy-Item "$PSScriptRoot\LICENSE", "$PSScriptRoot\THIRD-PARTY-NOTICES.md", "$PSScriptRoot\licenses" $app -Recurse -Force
"Built: $app\ReelCraft.exe"
