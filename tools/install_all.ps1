# Installs the current builds on every MackoDash board over the dash's
# Wi-Fi, and pushes SD themes first. Run from the repo with the laptop near
# the car and the dash on:
#
#   powershell -ExecutionPolicy Bypass -File tools\install_all.ps1 audi_b6
#
# Arguments are SD theme folders (under sd_themes\) to push. The sides and
# the knob install first; the centre last, as it serves the others.
param([string[]]$Themes = @())

$ErrorActionPreference = "Stop"
$root = Split-Path $PSScriptRoot -Parent
Set-Location $root
$dash = "http://192.168.4.1"

function Wait-Dash {
    for ($i = 0; $i -lt 30; $i++) {
        try { return (Invoke-WebRequest -UseBasicParsing "$dash/api/ota/status" -TimeoutSec 4).Content }
        catch { netsh wlan connect name=MackoDash | Out-Null; Start-Sleep 3 }
    }
    throw "Can't reach the dash at $dash. Is the laptop on the MackoDash Wi-Fi?"
}

function Install($target, $bin) {
    Write-Host "Installing $target ..."
    curl.exe -s -X POST --data-binary "@$bin" -H "Content-Type: application/octet-stream" "$dash/api/ota/upload?target=$target" | Out-Null
    for ($i = 0; $i -lt 60; $i++) {
        Start-Sleep 5
        try { $s = (Invoke-WebRequest -UseBasicParsing "$dash/api/ota/status" -TimeoutSec 5).Content } catch { $s = "" }
        if ($s -match '"state":"done"') { Write-Host "  $target done"; return }
        if ($s -match '"state":"error"') { throw "$target failed: $s" }
    }
    throw "$target timed out"
}

netsh wlan connect name=MackoDash | Out-Null
Start-Sleep 6
Wait-Dash | Out-Null

foreach ($theme in $Themes) {
    Write-Host "Pushing theme $theme ..."
    python tools/theme_push.py $theme
}

Install right apps/right_s3/build/mackodash_triple_right.bin
Install left apps/left_s3/build/mackodash_triple_left.bin
Install knob apps/knob_s3/build/mackodash_knob.bin

Write-Host "Installing center ..."
curl.exe -s -X POST --data-binary "@apps/center_p4/build/mackodash_triple_center.bin" -H "Content-Type: application/octet-stream" "$dash/api/ota/upload?target=center" | Out-Null
Start-Sleep 20
$status = Wait-Dash
Write-Host "  center back: $status"
Write-Host "All installed."
