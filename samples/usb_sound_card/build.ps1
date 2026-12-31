# Builds the sound card with CubeIDE's compiler. Add -Flash to load it onto the board.
# -SelfTest builds a version that shows a fixed test signal and scripted touches.
param([switch]$Flash, [switch]$SelfTest)
$ErrorActionPreference = 'Stop'
$plugins = 'C:\ST\STM32CubeIDE\STM32CubeIDE\plugins'
foreach ($p in 'gnu-tools-for-stm32', 'make') {
    $dir = Get-ChildItem $plugins -Directory -Filter "*externaltools.$p*win32*" |
        Sort-Object Name | Select-Object -Last 1
    $env:PATH = "$($dir.FullName)\tools\bin;$env:PATH"
}
Set-Location $PSScriptRoot
$out = if ($SelfTest) { 'build/selftest' } else { 'build/release' }
$defs = if ($SelfTest) { '-DSELF_TEST' } else { '' }
New-Item -ItemType Directory -Force $out | Out-Null
# The Git commit for the Settings page. The file only changes with the text, to save time.
$id = 'unknown build'
if ((Get-Command git -ErrorAction SilentlyContinue) -and (Test-Path ../../.git)) {
    $id = git rev-parse --short=7 HEAD
    if (git status --porcelain) { $id += '+' }
}
$line = "#define BUILD_ID `"$id`""
$file = "$PSScriptRoot/$out/build_id.h"
if (-not (Test-Path $file) -or ([IO.File]::ReadAllText($file).Trim() -ne $line)) {
    [IO.File]::WriteAllText($file, "$line`n")
}
make -s -j6 "OUT=$out" "DEFS=$defs"
if ($LASTEXITCODE -ne 0) { throw 'Build failed' }
if ($Flash) {
    & 'C:\Program Files\STMicroelectronics\STM32Cube\STM32CubeProgrammer\bin\STM32_Programmer_CLI.exe' `
        -c port=SWD mode=UR -w "$out/usb_sound_card.hex" -v -rst
    if ($LASTEXITCODE -ne 0) { throw 'Loading failed' }
}
