<#
Plays speech on Windows and checks what captionear-cli hears:
- of two apps, each instance hears only its own, also after it closes and reopens its sound;
- "all audio" hears an output that isn't the default one, once, and only while it's in use.
Needs a speech model. Usage: tests\capture.ps1 [-Build build] [-Output "part of an output's name"]
It plays to the default output, aloud, unless you name another. The part about "all audio" needs another, and
nothing else that is playing, or it hears a mix of the two.
#>
param([string]$Build = "$PSScriptRoot\..\build", [string]$Output = '')
$ErrorActionPreference = 'Stop'
$Build = (Resolve-Path $Build).Path
$cli = "$Build\src\captionear-cli.exe"
$whisper = (Select-String "$Build\CMakeCache.txt" -Pattern '^whisper\.cpp_SOURCE_DIR:\w+=(.+)$' | Select-Object -First 1).Matches[0].Groups[1].Value
$work = (New-Item -ItemType Directory "$env:TEMP\captionear-test-$PID").FullName
$listeners = @()

function Fail($why) {
    Get-ChildItem "$work\*.txt", "$work\*.err" | ForEach-Object { "--- $($_.Name)"; Get-Content $_ } | Out-Host
    throw "FAIL: $why"
}
function Listen($name, $options) {
    $process = Start-Process $cli -ArgumentList "$options --lang en --timing" -RedirectStandardOutput "$work\$name.txt" `
        -RedirectStandardError "$work\$name.err" -WindowStyle Hidden -PassThru
    $script:listeners += $process
}
function Heard($name) { [string](Get-Content "$work\$name.txt" -Raw) }
function Count($name, $words) { [regex]::Matches((Heard $name), $words, 'IgnoreCase').Count }
function Wait-Until($what, $seconds, $condition) {
    for ($i = 0; $i -lt $seconds * 5; $i++) { if (& $condition) { return }; Start-Sleep -Milliseconds 200 }
    Fail $what
}
function Status($name, $text) { Select-String -Quiet -Path "$work\$name.err" -Pattern $text }
function Play($app, $file) {
    $arguments = "`"$file`""
    if ($Output) { $arguments += " `"$Output`"" }
    Start-Process "$work\$app.exe" -ArgumentList $arguments -WindowStyle Hidden -PassThru
}

try {
    $a = "CaptionearTestA$PID"; $b = "CaptionearTestB$PID"
    foreach ($app in $a, $b) { Copy-Item "$Build\tests\play_wav.exe" "$work\$app.exe" }
    $speech = "$whisper\samples\jfk.wav"
    $format = New-Object -ComObject SAPI.SpAudioFormat
    $format.Type = 18  # 16 kHz, 16 bits, mono
    $file = New-Object -ComObject SAPI.SpFileStream
    $file.Format = $format
    $file.Open("$work\decoy.wav", 3)
    $voice = New-Object -ComObject SAPI.SpVoice
    $voice.AudioOutputStream = $file
    [void]$voice.Speak('<speak version="1.0" xmlns="http://www.w3.org/2001/10/synthesis" xml:lang="en-US">The library opens at nine in the morning. Please return your books before Friday afternoon.</speak>', 8)
    $file.Close()

    Listen a "--app $a"
    Listen b "--app $($b.ToLower())"
    Listen missing '--mic=Unplugged'
    if ($Output) { Listen all '' }
    Wait-Until 'they should be waiting' 60 { (Status a waiting) -and (Status b waiting) -and (Status missing waiting) -and (-not $Output -or (Status all listening)) }

    $playing = @((Play $a $speech), (Play $b "$work\decoy.wav"))
    $playing | Wait-Process
    Start-Sleep 1
    Play $a $speech | Wait-Process  # brand-new sound from the same app
    Wait-Until 'app A should be heard twice, before and after reopening' 30 { (Count a 'for your country') -ge 2 }
    Wait-Until "app B wasn't heard" 10 { (Count b library) -ge 1 }
    Start-Sleep 1

    if ((Count a 'fellow americans') -ne 2) { Fail 'app A should be heard twice' }
    if ((Count a 'library|books') -ne 0) { Fail 'app B leaked into app A' }
    if ((Count b 'americans|country') -ne 0) { Fail 'app A leaked into app B' }
    if (Heard missing) { Fail "a microphone that isn't there was replaced by another" }
    if ($Output) {
        # The first time, both play at once, so it may not make out what they say. And you may be playing something too.
        Wait-Until "all audio didn't hear it" 30 { (Count all 'for your country') -ge 1 }
        if ((Count all 'you can do for your country') -gt 2) { Fail 'all audio heard something twice' }
    }
    'a', 'b' | Where-Object { Test-Path "$work\$_.txt" } | ForEach-Object { "--- $_"; Get-Content "$work\$_.txt" }
    'PASS'
} finally {
    $listeners | Where-Object { -not $_.HasExited } | Stop-Process
    $listeners | Wait-Process -ErrorAction SilentlyContinue
    Start-Sleep 1  # until their output files are closed
    Remove-Item -Recurse -Force $work -ErrorAction Continue
}
