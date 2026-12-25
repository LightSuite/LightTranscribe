# Packs build\LightTranscribe.exe in build\package, with the SHA-256 of the ZIP, and tests the program inside it.
# Run build.bat before. If SIGN_PFX_BASE64 and SIGN_PFX_PASSWORD are in the environment, the program is signed.
param([string]$Tag)
$ErrorActionPreference = 'Stop'
$root = Split-Path $PSScriptRoot
$stage = Join-Path $root 'build\stage'
$out = Join-Path $root 'build\package'
$exe = Join-Path $stage 'LightTranscribe.exe'
foreach ($dir in $stage, $out) {
    if (Test-Path $dir) { Remove-Item $dir -Recurse -Force }
    New-Item -ItemType Directory $dir | Out-Null
}
Copy-Item (Join-Path $root 'build\LightTranscribe.exe') $exe
Copy-Item (Join-Path $root 'LICENSE') (Join-Path $stage 'LICENSE.txt')

$info = (Get-Item $exe).VersionInfo
$version = $info.FileVersion
if ("$($info.FileMajorPart).$($info.FileMinorPart).$($info.FileBuildPart)" -ne $version) {
    throw "The numbers and the text of the version are different in src\app_version.h"
}
if ($Tag -and $Tag -cne "v$version") { throw "The tag is $Tag and the program is v$version" }

if ($env:SIGN_PFX_BASE64) {
    $signtool = Get-ChildItem "${env:ProgramFiles(x86)}\Windows Kits\10\bin\*\x64\signtool.exe" |
        Sort-Object { [version]$_.Directory.Parent.Name } | Select-Object -Last 1
    if (-not $signtool) { throw 'signtool.exe not found' }
    $pfx = Join-Path ([IO.Path]::GetTempPath()) "LightTranscribe-$PID.pfx"
    try {
        [IO.File]::WriteAllBytes($pfx, [Convert]::FromBase64String($env:SIGN_PFX_BASE64))
        & $signtool.FullName sign /q /fd SHA256 /f $pfx /p $env:SIGN_PFX_PASSWORD /tr http://timestamp.digicert.com /td SHA256 $exe
        if ($LASTEXITCODE -ne 0) { throw 'signtool failed' }
    } finally {
        Remove-Item $pfx -Force -ErrorAction SilentlyContinue
    }
}
# The signature counts too.
if ((Get-Item $exe).Length -gt 512000) { throw 'The program is larger than 500 KB' }

$name = "LightTranscribe-v$version-win64.zip"
$zip = Join-Path $out $name
Compress-Archive -Path (Join-Path $stage '*') -DestinationPath $zip
$hash = (Get-FileHash $zip -Algorithm SHA256).Hash.ToLowerInvariant()
[IO.File]::WriteAllText("$zip.sha256", "$hash  $name`n")

Remove-Item $stage -Recurse -Force
Expand-Archive $zip $stage
try {
    & (Join-Path $PSScriptRoot 'test-exe.ps1') -Exe $exe
} catch {
    Remove-Item $out -Recurse -Force
    throw
}

$signed = if ($env:SIGN_PFX_BASE64) { 'signed' } else { 'not signed' }
Write-Host "${name}: $((Get-Item $zip).Length) bytes, $signed"
Write-Host "SHA-256: $hash"
Write-Host 'PACKAGE_OK'
