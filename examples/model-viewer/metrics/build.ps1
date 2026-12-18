# Run in a VS developer PowerShell with Ninja, slangc, Emscripten and CMake in PATH.
[CmdletBinding()]
param(
    [Parameter(Mandatory = $true)][string]$SourceRoot,
    [Parameter(Mandatory = $true)][string]$OutputRoot,
    [string]$GlmPath,
    [ValidateSet('both', 'web', 'native')][string]$Backend = 'both'
)
$ErrorActionPreference = 'Stop'
$root = (Resolve-Path -LiteralPath $SourceRoot).Path
$out = [IO.Path]::GetFullPath($OutputRoot)
$base = @('-G', 'Ninja', '-S', $PSScriptRoot, '-DCMAKE_BUILD_TYPE=Release', '-DVIEWER_METRICS=ON',
          "-DRAYSYNAPSE_ROOT=$root")
if($GlmPath) {
    $glm = (Resolve-Path -LiteralPath $GlmPath).Path
    $base += "-DFETCHCONTENT_SOURCE_DIR_GLM=$glm"
}
foreach($api in @('native','web')) {
    if($Backend -ne 'both' -and $api -ne $Backend) { continue }
    $target = Join-Path $out $api
    if($api -eq 'native') { cmake @base -B "$target" }
    else { emcmake cmake @base -B "$target" }
    if($LASTEXITCODE) { throw "Configure failed on $api" }
    cmake --build "$target" --target viewer-metrics --parallel 2
    if($LASTEXITCODE) { throw "Build failed on $api" }
    Write-Output "Use --$api $target/player"
}
