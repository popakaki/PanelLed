# Build + flash MC1368C + ESP32-C3 Super Mini
# Usage: powershell -ExecutionPolicy Bypass -File tools\build_flash.ps1 [-Port COM3]
param([string]$Port = "COM3")

$ErrorActionPreference = "Stop"
$root = Split-Path -Parent $PSScriptRoot
$ws   = Split-Path -Parent $root
$pio  = Join-Path $ws ".pio"

$env:PLATFORMIO_CORE_DIR      = $pio
$env:PLATFORMIO_PACKAGES_DIR  = Join-Path $pio "packages"
$env:PLATFORMIO_PLATFORMS_DIR = Join-Path $pio "platforms"
$env:PLATFORMIO_SETTING_ENABLE_TELEMETRY = "false"
$env:PLATFORMIO_DISABLE_PROGRESSBAR = "true"

Write-Host "=== BUILD ===" -ForegroundColor Cyan
python -m platformio run -d $root
if ($LASTEXITCODE -ne 0) { throw "build failed" }

$b   = Join-Path $ws ".pio-build\esp32-c3-super-mini"
$esp = Join-Path $pio "packages\tool-esptoolpy@1.40501.0\esptool.py"
$ba  = Join-Path $pio "packages\framework-arduinoespressif32\tools\partitions\boot_app0.bin"

Write-Host "=== FLASH $Port ===" -ForegroundColor Cyan
python $esp --chip esp32c3 --port $Port --baud 460800 --before default_reset --after hard_reset write_flash -z --flash_mode dio --flash_freq 80m --flash_size 4MB 0x0 "$b\bootloader.bin" 0x8000 "$b\partitions.bin" 0xe000 "$ba" 0x10000 "$b\firmware.bin"
if ($LASTEXITCODE -ne 0) { throw "flash failed" }

Write-Host ""
Write-Host "DONE. If the LCD stays dark, press RESET on the board." -ForegroundColor Green
Write-Host "Serial monitor: python -m platformio device monitor -p $Port -b 115200"
