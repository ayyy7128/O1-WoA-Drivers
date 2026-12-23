param(
    [Parameter(Mandatory=$true)]
    [ValidateSet('a', 'b')]
    [string]$Slot,
    [string]$Serial = ''
)

$ErrorActionPreference = 'Stop'
$ProfilePath = 'F:\WOA\jinghu_woa\v2_reboot\device_info\device_profile.json'
if (-not $Serial) {
    if (-not (Test-Path -LiteralPath $ProfilePath)) {
        throw "Missing $ProfilePath; pass -Serial explicitly or run step0_collect_and_backup_jinghu.py first."
    }
    $prof = Get-Content -LiteralPath $ProfilePath -Raw | ConvertFrom-Json
    $Serial = $prof.serial
}
if (-not $Serial -or $Serial -eq '<YOUR_DIJUN_SERIAL>') {
    throw "Refusing to switch slot for forbidden/empty serial: $Serial"
}

$prevPref = $ErrorActionPreference
$ErrorActionPreference = 'Continue'
$prodOut = & fastboot -s $Serial getvar product 2>&1 | Out-String
$ErrorActionPreference = $prevPref
if ($prodOut -notmatch 'product:\s*jinghu') {
    throw "Device $Serial is NOT jinghu! Output: $prodOut"
}
Write-Host "Switching jinghu ($Serial) active slot -> $Slot and rebooting..."
$ErrorActionPreference = 'Continue'
& fastboot -s $Serial set_active $Slot
if ($LASTEXITCODE -ne 0) { throw "fastboot set_active $Slot failed ($LASTEXITCODE)" }
& fastboot -s $Serial reboot
if ($LASTEXITCODE -ne 0) { throw "fastboot reboot failed ($LASTEXITCODE)" }
