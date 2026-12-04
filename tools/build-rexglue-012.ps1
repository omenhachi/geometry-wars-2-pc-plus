<#
.SYNOPSIS
  Builds and installs ReXGlue 0.12 for the Experimental build, from a checkout of tag v0.12.0 with
  patches\rexglue-sdk-012 applied.

.DESCRIPTION
  Applies each patch that is not applied yet (git apply --check), then configures (preset win-amd64) and builds the
  install target, which installs into <checkout>\out\install\win-amd64. tools\build-experimental.ps1 builds against it.

.EXAMPLE
  .\tools\build-rexglue-012.ps1 -Source D:\src\rexglue-0.12
#>
param(
    [string]$Source = $env:GW2_REXGLUE012_SOURCE,
    [string]$Config = 'Release'
)
$ErrorActionPreference = 'Stop'
if (-not $Source -or -not (Test-Path (Join-Path $Source 'CMakePresets.json'))) {
    throw 'Pass -Source (or set GW2_REXGLUE012_SOURCE) to a ReXGlue v0.12.0 checkout'
}
$Root = Split-Path $PSScriptRoot -Parent
. (Join-Path $PSScriptRoot 'rexruntime-patch.ps1')

foreach ($patch in Get-ChildItem (Join-Path $Root 'patches\rexglue-sdk-012') -Filter '*.patch' | Sort-Object Name) {
    & git -C $Source apply --check $patch.FullName 2>$null
    if ($LASTEXITCODE -eq 0) {
        & git -C $Source apply $patch.FullName
        if ($LASTEXITCODE) { throw "Could not apply $($patch.Name)" }
        Write-Host "Applied $($patch.Name)"
    } else {
        & git -C $Source apply --reverse --check $patch.FullName 2>$null
        if ($LASTEXITCODE) { throw "$($patch.Name) neither applies nor is applied: is this v0.12.0?" }
        Write-Host "Already applied: $($patch.Name)"
    }
}

$vsRoot = Get-VisualStudioRoot
$vsDevCmd = Join-Path $vsRoot 'Common7\Tools\VsDevCmd.bat'
$env:PATH = (($env:PATH -split ';') | Where-Object { $_ -and $_ -notmatch '\\msys64\\' }) -join ';'
foreach ($line in (cmd.exe /c "`"$vsDevCmd`" -arch=x64 -host_arch=x64 -no_logo >nul && set")) {
    if ($line -match '^([^=]+)=(.*)$') { Set-Item -Path "Env:$($Matches[1])" -Value $Matches[2] }
}
$env:PATH = "$(Join-Path $vsRoot 'VC\Tools\Llvm\x64\bin');$(Join-Path $vsRoot 'Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin');$(Join-Path $vsRoot 'Common7\IDE\CommonExtensions\Microsoft\CMake\Ninja');$env:PATH"
Push-Location $Source
try {
    if (-not (Test-Path out\build\win-amd64\build.ninja)) {
        & cmake --preset win-amd64
        if ($LASTEXITCODE) { throw "configure failed ($LASTEXITCODE)" }
    }
    & cmake --build out/build/win-amd64 --config $Config --target install
    if ($LASTEXITCODE) { throw "build failed ($LASTEXITCODE)" }
} finally { Pop-Location }
Write-Host "ReXGlue 0.12 $Config installed in $(Join-Path $Source 'out\install\win-amd64')"
