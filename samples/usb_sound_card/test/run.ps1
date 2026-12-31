# Tests the sound processing and the gestures on the PC. Needs Visual Studio (C++) and Python with SciPy.
$ErrorActionPreference = 'Stop'
$out = Join-Path (Split-Path $PSScriptRoot) 'build\host'
New-Item -ItemType Directory -Force $out | Out-Null
if (-not (Test-Path "$out\speech.wav")) {
    Add-Type -AssemblyName System.Speech
    $v = New-Object System.Speech.Synthesis.SpeechSynthesizer
    $v.SetOutputToWaveFile("$out\speech.wav")
    $v.SelectVoice('Microsoft David Desktop')
    $v.Speak('The birch canoe slid on the smooth planks. Glue the sheet to the dark blue background.')
    $v.SelectVoice('Microsoft Zira Desktop')
    $v.Speak('It is easy to tell the depth of a well. These days a chicken leg is a rare dish.')
    $v.SetOutputToNull()
    $v.Dispose()
}
$vs = & "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe" -latest -property installationPath
Push-Location $out
cmd /c "`"$vs\VC\Auxiliary\Build\vcvars64.bat`" >nul && cl /nologo /O2 /W3 /LD /I..\..\Inc ..\..\test\host.c ..\..\Src\echo_cancel.c ..\..\Src\echo_guard.c ..\..\Src\voice_fx.c /Fe:host.dll && cl /nologo /O2 /W3 /LD /I..\..\Inc ..\..\test\host_sound.c ..\..\Src\sounds.c /Fe:sound.dll && cl /nologo /O2 /W3 /LD /I..\..\Inc ..\..\test\host_play.c /Fe:play.dll && cl /nologo /O2 /W3 /LD /I..\..\Inc ..\..\test\host_joystick.c /Fe:joystick.dll"
$built = $LASTEXITCODE
Pop-Location
if ($built -ne 0) { throw 'Build failed' }
# All tests at the same time
$jobs = @('test_mic_enhance.py', 'delays'), @('test_mic_enhance.py', 'methods'), @('test_play_fx.py', ''),
    @('test_voice_fx.py', ''), @('test_soundboard.py', ''), @('test_joystick.py', ''), @('test_echo.py', 'learn'), @('test_echo.py', 'talk'), @('test_echo.py', 'call')
$tests = foreach ($j in $jobs) {
    $p = Start-Process python -ArgumentList "`"$PSScriptRoot\$($j[0])`" `"$out`" $($j[1])" -NoNewWindow -PassThru
    $null = $p.Handle # keeps the exit code available
    $p
}
$tests | Wait-Process
exit ($tests | Measure-Object ExitCode -Maximum).Maximum
