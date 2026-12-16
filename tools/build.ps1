# Runs idf.py for one firmware project. Run it from an ESP-IDF PowerShell.
#   tools\build.ps1 -Node display build flash monitor
#   tools\build.ps1 -Node sensor -Room 2 menuconfig
#   tools\build.ps1 -Node sensor -Room 2 build flash monitor
# Each sensor room gets its own build folder and generated sdkconfig (both gitignored).
[CmdletBinding(PositionalBinding = $false)]
param(
    [Parameter(Mandatory = $true)]
    [ValidateSet("display", "sensor")]
    [string]$Node,

    [ValidateRange(1, 9)]
    [int]$Room,

    [Parameter(ValueFromRemainingArguments = $true)]
    [string[]]$IdfArgs
)

$repoRoot = Split-Path -Parent $PSScriptRoot

if ($Node -eq "display") {
    $project = Join-Path $repoRoot "firmware\display-node"
    $opts = @()
} else {
    if (-not $Room) {
        throw "Sensor builds need -Room <n> (an sdkconfig.defaults.room_<n> overlay)."
    }
    $project = Join-Path $repoRoot "firmware\heat-sensor-node"
    $opts = @("-B", "build_room_$Room",
              "-D", "SDKCONFIG=sdkconfig.room_$Room",
              "-D", "SDKCONFIG_DEFAULTS=sdkconfig.defaults;sdkconfig.defaults.room_$Room")
}

if (-not $IdfArgs) {
    $IdfArgs = @("build")
}

Push-Location $project
try {
    idf.py @opts @IdfArgs
    exit $LASTEXITCODE
} finally {
    Pop-Location
}
