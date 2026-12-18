<#
.SYNOPSIS
Build and test TeyvatGuide in a separate, out-of-source x64 build tree.
.DESCRIPTION
Requires CMake 3.20+ and either a Visual Studio C++/Windows SDK workload or
a MinGW-w64 x64 toolchain with C++20 threads (e.g. MSYS2 UCRT64).
Does not download software, modify system settings, or launch the game.
.EXAMPLE
.\scripts\build_windows.ps1
.EXAMPLE
.\scripts\build_windows.ps1 -Toolchain MinGW -Jobs 4 -Benchmark
.EXAMPLE
.\scripts\build_windows.ps1 -BuildDir D:\tg-build -NoAVX2
#>
[CmdletBinding()]
param(
  [ValidateSet('MSVC','MinGW')][string]$Toolchain = 'MSVC',
  [ValidateSet('Debug','Release','RelWithDebInfo')][string]$Configuration = 'Release',
  [string]$BuildDir = '',
  [ValidateRange(1,64)][int]$Jobs = 4,
  [switch]$NoAVX2,
  [switch]$SkipTests,
  [switch]$Benchmark
)
Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'
$Root = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
if (-not $BuildDir) { $BuildDir = Join-Path $Root ("build-" + $Toolchain.ToLowerInvariant()) }
if (-not [IO.Path]::IsPathRooted($BuildDir)) { $BuildDir = Join-Path (Get-Location).Path $BuildDir }
$BuildDir = [IO.Path]::GetFullPath($BuildDir)
if ($BuildDir.TrimEnd('\','/') -eq $Root.TrimEnd('\','/')) { throw 'Use an out-of-source build directory.' }
function Invoke-Checked([string]$Program, [string[]]$Arguments) {
  & $Program @Arguments
  if ($LASTEXITCODE -ne 0) { throw "$Program failed with code $LASTEXITCODE" }
}
$null = Get-Command cmake -ErrorAction Stop
$Options = @('-S',$Root,'-B',$BuildDir,'-DGT_BUILD_RUNTIME=ON','-DBUILD_TESTING=ON')
if ($Toolchain -eq 'MSVC') {
  # Without -G, CMake selects the latest installed Visual Studio generator.
  $Options += @('-A','x64')
} else {
  $null = Get-Command 'g++.exe' -ErrorAction Stop
  $null = Get-Command 'mingw32-make.exe' -ErrorAction Stop
  $Options += @('-G','MinGW Makefiles',"-DCMAKE_BUILD_TYPE=$Configuration")
}
if ($NoAVX2) { $Options += '-DGT_ENABLE_AVX2=OFF' } else { $Options += '-DGT_ENABLE_AVX2=ON' }
Invoke-Checked 'cmake' $Options
Invoke-Checked 'cmake' @('--build',$BuildDir,'--config',$Configuration,'--parallel',"$Jobs")
if (-not $SkipTests) {
  Invoke-Checked 'ctest' @('--test-dir',$BuildDir,'-C',$Configuration,'--output-on-failure')
}
$Bin = Join-Path $BuildDir 'bin'
foreach ($Name in @('TeyvatGuide.exe','gtrack_core.dll','gmap-build.exe','groute-check.exe')) {
  if (-not (Test-Path (Join-Path $Bin $Name) -PathType Leaf)) { throw "Missing product: $Name" }
}
if ($Benchmark) { Invoke-Checked (Join-Path $Bin 'gtrack-bench.exe') @('500') }
Write-Host "Ready: $Bin"
