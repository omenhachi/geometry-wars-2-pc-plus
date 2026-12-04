<#
.SYNOPSIS
  Builds the Experimental build (core012: the game on ReXGlue 0.12) into
  core012\out\build\win-amd64\<Config>. Run tools\build-rexglue-012.ps1 first.

.EXAMPLE
  .\tools\build-experimental.ps1 -Source D:\src\rexglue-0.12
  .\tools\build-experimental.ps1 -Configure      # after adding or removing source files
#>
param(
    [string]$Source = $env:GW2_REXGLUE012_SOURCE,
    [string]$Config = 'Release',
    [switch]$Configure
)
$ErrorActionPreference = 'Stop'
if (-not $Source -or -not (Test-Path (Join-Path $Source 'out\install\win-amd64\lib\cmake'))) {
    throw 'Pass -Source (or set GW2_REXGLUE012_SOURCE) to the ReXGlue 0.12 checkout built by tools\build-rexglue-012.ps1'
}
$Root = Split-Path $PSScriptRoot -Parent
. (Join-Path $PSScriptRoot 'rexruntime-patch.ps1')
$vsRoot = Get-VisualStudioRoot
$vsDevCmd = Join-Path $vsRoot 'Common7\Tools\VsDevCmd.bat'
$env:PATH = (($env:PATH -split ';') | Where-Object { $_ -and $_ -notmatch '\\msys64\\' }) -join ';'
foreach ($line in (cmd.exe /c "`"$vsDevCmd`" -arch=x64 -host_arch=x64 -no_logo >nul && set")) {
    if ($line -match '^([^=]+)=(.*)$') { Set-Item -Path "Env:$($Matches[1])" -Value $Matches[2] }
}
$env:PATH = "$(Join-Path $vsRoot 'VC\Tools\Llvm\x64\bin');$(Join-Path $vsRoot 'Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin');$(Join-Path $vsRoot 'Common7\IDE\CommonExtensions\Microsoft\CMake\Ninja');$env:PATH"
$sourceCMake = $Source.Replace('\', '/')
Push-Location (Join-Path $Root 'core012')
try {
    if ($Configure -or -not (Test-Path out\build\win-amd64\build.ninja)) {
        & cmake --preset win-amd64 "-DCMAKE_PREFIX_PATH=$sourceCMake/out/install/win-amd64" `
            "-DGW2_REXGLUE012_SOURCE=$sourceCMake" -DCMAKE_FIND_PACKAGE_NO_PACKAGE_REGISTRY=ON
        if ($LASTEXITCODE) { throw "configure failed ($LASTEXITCODE)" }
    }
    & cmake --build out/build/win-amd64 --config $Config
    if ($LASTEXITCODE) { throw "build failed ($LASTEXITCODE)" }
} finally { Pop-Location }
Write-Host "Experimental $Config built: $(Join-Path $Root "core012\out\build\win-amd64\$Config")"
