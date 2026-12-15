param(
    [Parameter(Mandatory = $true)][string]$BaselinePreset,
    [Parameter(Mandatory = $true)][string]$SimdPreset
)

$ErrorActionPreference = "Stop"

$scriptDir = Split-Path -Parent $MyInvocation.MyCommand.Path
$examplesFile = Join-Path $scriptDir "wasm_examples.sh"
$line = Get-Content -LiteralPath $examplesFile | Where-Object { $_ -match "^WASM_EXAMPLES=\(" } | Select-Object -First 1
if (-not $line) {
    throw "Missing WASM_EXAMPLES in $examplesFile"
}

$match = [regex]::Match($line, "^WASM_EXAMPLES=\((?<items>.*)\)$")
if (-not $match.Success) {
    throw "Could not parse WASM_EXAMPLES in $examplesFile"
}

$examples = $match.Groups["items"].Value.Split(" ", [System.StringSplitOptions]::RemoveEmptyEntries)
$cache = Get-Content -Raw -LiteralPath "build/_cmake/$BaselinePreset/CMakeCache.txt"
if ($cache -match '(?m)^NT_INPUT_MAX_GAMEPADS:STRING=(\d+)' -and [int]$Matches[1] -ge 4) {
    $examples += "gamepad_showcase"
}
foreach ($example in $examples) {
    & (Join-Path $scriptDir "package_wasm_simd.ps1") $example $BaselinePreset $SimdPreset
}
