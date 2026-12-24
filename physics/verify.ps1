param([switch]$Austria, [switch]$Game, [switch]$Grid, [switch]$CD)
$buildRom = $Austria -or $Game -or $Grid -or $CD
$ErrorActionPreference = 'Stop'
if (!$env:ARM_TOOLS) {
    $env:ARM_TOOLS = Join-Path $env:TEMP 'ignition-arm-compiler'
}
if (!$env:IGNITION_C99) {
    $env:IGNITION_C99 = Join-Path $env:TEMP 'ignition-c99-7665e4'
}
$tools = $env:ARM_TOOLS
$source = $env:IGNITION_C99
$revision = 'b7244fc104df1d12abf140c5711492f4de681efd'
if (!$buildRom -and !(Test-Path -LiteralPath $source)) {
    git init --quiet $source
    git -C $source fetch --quiet --depth=1 https://github.com/xesf/ignition.git $revision
    if ($LASTEXITCODE) { throw 'git fetch failed' }
    git -C $source checkout --quiet --detach FETCH_HEAD
}
if (!$buildRom -and (git -C $source rev-parse HEAD) -ne $revision) { throw 'Unexpected source revision' }
New-Item -ItemType Directory -Force -Path $tools | Out-Null
if (!(Test-Path "$tools\bin\arm-none-eabi-gcc.exe")) {
    $url = 'https://developer.arm.com/-/media/Files/downloads/gnu/14.2.rel1/binrel/arm-gnu-toolchain-14.2.rel1-mingw-w64-i686-arm-none-eabi.zip'
    Invoke-WebRequest $url -OutFile "$tools\arm.zip"
    if ((Get-FileHash "$tools\arm.zip").Hash -ne '6FACB152CE431BA9A4517E939EA46F057380F8F1E56B62E8712B3F3B87D994E1') { throw 'Unexpected toolchain archive' }
    tar.exe -xf "$tools\arm.zip" -C $tools
    if ($LASTEXITCODE) { throw 'Toolchain extraction failed' }
}
if ($CD) {
    $env:PYTHONPATH = "$tools\cd-python;$env:PYTHONPATH"
    python -c "import importlib.util as u, sys; sys.exit(any(u.find_spec(n) is None for n in ('numpy','lz4','audioop','PIL')))"
    if ($LASTEXITCODE) {
        python -m pip install --target "$tools\cd-python" numpy lz4 Pillow "audioop-lts; python_version >= '3.13'"
        if ($LASTEXITCODE) { throw 'CD audio dependencies could not be installed' }
    }
    python "$PSScriptRoot\..\renderer\build_cd.py" --fresh
    exit $LASTEXITCODE
}
if ($Grid) {
    python "$PSScriptRoot\..\renderer\build_grid.py"
    exit $LASTEXITCODE
}
if ($Austria) {
    python "$PSScriptRoot\..\renderer\build_scene.py" --austria
    exit $LASTEXITCODE
}
if ($Game) {
    python "$PSScriptRoot\..\renderer\build_scene.py"
    exit $LASTEXITCODE
}
if (!(Test-Path "$tools\ziglang\zig.exe")) {
    python -m pip install --target $tools ziglang==0.13.0
    if ($LASTEXITCODE) { throw 'Zig install failed' }
}
if (!(Test-Path "$tools\core\mgba_libretro.dll")) {
    Invoke-WebRequest https://buildbot.libretro.com/nightly/windows/x86_64/latest/mgba_libretro.dll.zip -OutFile "$tools\core.zip"
    Expand-Archive "$tools\core.zip" "$tools\core" -Force
}
python "$PSScriptRoot\check.py"
exit $LASTEXITCODE
