param(
    [string] $Compiler = "x86_64-w64-mingw32-g++",
    [string] $Windres = "x86_64-w64-mingw32-windres",
    [string] $Preprocessor = "x86_64-w64-mingw32-gcc",
    [string] $Output = "player_start.exe"
)
$ErrorActionPreference = 'Stop'
$dest = $ExecutionContext.SessionState.Path.GetUnresolvedProviderPathFromPSPath($Output)
$res = Join-Path ([IO.Path]::GetTempPath()) ("player-icon-" + [guid]::NewGuid() + ".o")
Push-Location $PSScriptRoot
try {
    & $Windres "--preprocessor=$Preprocessor" '--preprocessor-arg=-E' '--preprocessor-arg=-xc' '--preprocessor-arg=-DRC_INVOKED' player_start.rc -O coff $res
    if ($LASTEXITCODE -ne 0) { throw 'Cannot compile the startup icon' }
    & $Compiler -std=c++20 -O2 -municode -mwindows -static -s -Wall -Wextra player_start.cpp $res -o $dest
    if ($LASTEXITCODE -ne 0) { throw 'Cannot build portable player startup executable' }
} finally {
    Remove-Item -LiteralPath $res -ErrorAction SilentlyContinue
    Pop-Location
}
