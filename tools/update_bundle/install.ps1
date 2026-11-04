# MackoDash update: installs the firmware in .\firmware on every board and
# copies each theme folder in .\themes onto the dash's SD card, over the
# dash's Wi-Fi. Needs only Windows (curl and netsh are built in).
# Run INSTALL.bat with the laptop near the car and the dash on.

$ErrorActionPreference = "Stop"
Set-Location $PSScriptRoot
$dash = "http://192.168.4.1"

function Status {
    try { return (Invoke-WebRequest -UseBasicParsing "$dash/api/ota/status" -TimeoutSec 4).Content }
    catch { return $null }
}

function Wait-Dash {
    for ($i = 0; $i -lt 40; $i++) {
        $s = Status
        if ($s) { return $s }
        netsh wlan connect name=MackoDash | Out-Null
        Start-Sleep 3
    }
    throw "Can't reach the dash. Is it on, and is the laptop on the MackoDash Wi-Fi?"
}

function Install($target, $file) {
    if (-not (Test-Path "firmware\$file")) { return }
    Write-Host "Installing $target ..." -NoNewline
    $reply = curl.exe -s -X POST --data-binary "@firmware\$file" -H "Content-Type: application/octet-stream" "$dash/api/ota/upload?target=$target"
    if ($reply -notmatch '"ok":true') { throw "$target was refused: $reply" }
    for ($i = 0; $i -lt 72; $i++) {
        Start-Sleep 5
        Write-Host "." -NoNewline
        $s = Status
        if ($s -match '"state":"done"') { Write-Host " done"; return }
        if ($s -match '"state":"error"') { throw "$target failed: $s" }
    }
    throw "$target timed out"
}

Write-Host "Joining the MackoDash Wi-Fi ..."
netsh wlan connect name=MackoDash | Out-Null
Start-Sleep 6
Wait-Dash | Out-Null
Write-Host "Connected to the dash."

foreach ($theme in Get-ChildItem themes -Directory -ErrorAction SilentlyContinue) {
    foreach ($file in Get-ChildItem $theme.FullName -File) {
        Write-Host "Copying theme $($theme.Name)\$($file.Name) ..."
        $reply = curl.exe -s -X POST --data-binary "@$($file.FullName)" -H "Content-Type: application/octet-stream" "$dash/api/theme/file?theme=$($theme.Name)&name=$($file.Name)"
        if ($reply -notmatch '"size"') { throw "Theme file $($file.Name) failed: $reply" }
    }
}

# The radio app waits on the dash's SD card; the radio downloads it from there.
if (Test-Path "firmware\mackodash.apk") {
    Write-Host "Copying the radio app ..."
    $reply = curl.exe -s -X POST --data-binary "@firmware\mackodash.apk" -H "Content-Type: application/octet-stream" "$dash/api/theme/file?theme=app&name=mackodash.apk"
    if ($reply -notmatch '"size"') { throw "Radio app copy failed: $reply" }
}

Install right right.bin
Install left left.bin
# A knob that's off or out of range shouldn't stop the others either.
try { Install knob knob.bin }
catch { Write-Host ""; Write-Host "Knob skipped: $_ (turn it on and run again)" -ForegroundColor Yellow }
# An offline climate node shouldn't stop the centre from updating.
try { Install climate climate.bin }
catch { Write-Host ""; Write-Host "Climate node skipped: $_ (power-cycle it and run again)" -ForegroundColor Yellow }

if (Test-Path "firmware\center.bin") {
    Write-Host "Installing center ..."
    $reply = curl.exe -s -X POST --data-binary "@firmware\center.bin" -H "Content-Type: application/octet-stream" "$dash/api/ota/upload?target=center"
    if ($reply -notmatch '"ok":true') { throw "center was refused: $reply" }
    Start-Sleep 20
    Wait-Dash | Out-Null
}
Write-Host ""
Write-Host "All installed. Pick the theme in the app: Settings > Theme & screens." -ForegroundColor Green
if (Test-Path "firmware\mackodash.apk") {
    Write-Host "Radio app: on the radio, open this in the browser and install it:" -ForegroundColor Green
    Write-Host "  $dash/api/theme/file?theme=app&name=mackodash.apk" -ForegroundColor Green
}
