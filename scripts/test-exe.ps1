# Tests the program from outside, without the tools that it downloads.
param([string]$Exe = (Join-Path $PSScriptRoot '..\build\LightTranscribe.exe'))
$ErrorActionPreference = 'Stop'
$Exe = (Resolve-Path $Exe).Path
$tmp = Join-Path ([IO.Path]::GetTempPath()) "lighttranscribe-test-$PID"
New-Item -ItemType Directory $tmp | Out-Null
try {
    function Test-Run([string]$Name, [int[]]$Code, [string[]]$Arguments) {
        $p = Start-Process $Exe -ArgumentList $Arguments -PassThru -RedirectStandardOutput "$tmp\out" -RedirectStandardError "$tmp\err"
        $null = $p.Handle
        if (-not $p.WaitForExit(30000)) { $p.Kill(); throw "${Name}: it did not end" }
        if ($p.ExitCode -notin $Code) { throw "${Name}: exit code $($p.ExitCode), expected $Code" }
    }
    Test-Run 'nothing to do' 2 @('--auto')
    Test-Run 'unknown option' 2 @('--auto', '--exec', 'calc')
    Test-Run 'option without value' 2 @('--auto', 'a.mp4', '--lang')
    Test-Run 'list that does not exist' 2 @('--auto', '--list', "$tmp\no.txt")
    # 3 without the tools. With them, 1: the file does not exist.
    Test-Run 'file that does not exist' 1, 3 @('--auto', "$tmp\no.mp4")
} finally {
    Remove-Item $tmp -Recurse -Force
}
Write-Host 'EXE_OK'
