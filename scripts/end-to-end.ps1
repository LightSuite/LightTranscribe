# Downloads the tools if they are missing, and transcribes a text that is known. Run build.bat before.
$ErrorActionPreference = 'Stop'
$exe = (Resolve-Path (Join-Path $PSScriptRoot '..\build\LightTranscribe.exe')).Path
$tmp = Join-Path ([IO.Path]::GetTempPath()) "lighttranscribe-e2e-$PID"
New-Item -ItemType Directory $tmp | Out-Null
try {
    $make = @"
Add-Type -AssemblyName System.Speech
`$s = New-Object System.Speech.Synthesis.SpeechSynthesizer
`$s.SelectVoiceByHints('NotSet', 'NotSet', 0, [Globalization.CultureInfo]'en-US')
`$s.SetOutputToWaveFile('$tmp\voice.wav')
`$s.Speak('Good morning. Please send the invoice to the warehouse before Friday. Thank you.')
`$s.Dispose()
"@
    powershell.exe -NoProfile -Command $make
    if (-not (Test-Path "$tmp\voice.wav")) { throw 'The voice of Windows is not available' }
    $p = Start-Process $exe -ArgumentList '--auto', '--download', '--lang', 'en', '--out', "$tmp\out", "$tmp\voice.wav" -PassThru -RedirectStandardOutput "$tmp\json" -RedirectStandardError "$tmp\err"
    $null = $p.Handle
    if (-not $p.WaitForExit(1500000)) { $p.Kill(); throw 'It did not end' }
    Get-Content "$tmp\err", "$tmp\json" -Encoding UTF8 | Write-Host
    if ($p.ExitCode -ne 0) { throw "Exit code $($p.ExitCode)" }
    $line = Get-Content "$tmp\out\transcripts.jsonl" -Encoding UTF8 | ConvertFrom-Json
    Write-Host $line.text
    foreach ($word in 'invoice', 'warehouse', 'Friday') {
        if ($line.text -notmatch $word) { throw "The text does not have '$word'" }
    }
    foreach ($file in 'voice.md', 'voice.srt') {
        if (-not (Test-Path "$tmp\out\$file")) { throw "$file is missing" }
    }
} finally {
    Remove-Item $tmp -Recurse -Force
}
Write-Host 'END_TO_END_OK'
