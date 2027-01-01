param(
    [string]$ReleaseDir = "build\win\vs2026\release",
    [string]$OutputZip = "build\AnyEm_Release.zip",
    [string]$ExtraCopyZip = ""
)

$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName System.IO.Compression
Add-Type -AssemblyName System.IO.Compression.FileSystem

$repoRoot = Split-Path -Parent $MyInvocation.MyCommand.Path
if ([string]::IsNullOrWhiteSpace($repoRoot)) { $repoRoot = (Get-Location).Path }

$relRoot = if ([System.IO.Path]::IsPathRooted($ReleaseDir)) { $ReleaseDir } else { Join-Path $repoRoot $ReleaseDir }
$outZipPath = if ([System.IO.Path]::IsPathRooted($OutputZip)) { $OutputZip } else { Join-Path $repoRoot $OutputZip }

if (-not (Test-Path -LiteralPath $relRoot)) {
    throw "Release build directory not found: $relRoot"
}

$stageRoot = Join-Path ([System.IO.Path]::GetDirectoryName($outZipPath)) "_bundle_stage_tmp"
if (Test-Path -LiteralPath $stageRoot) {
    Remove-Item -LiteralPath $stageRoot -Recurse -Force
}

$steamRoot   = Join-Path $stageRoot "Steam"
$steamX64    = Join-Path $steamRoot "x64"
$steamX86    = Join-Path $steamRoot "x86"
$steamSet64  = Join-Path $steamX64  "steam_settings"
$steamSet86  = Join-Path $steamX86  "steam_settings"
$steamTools  = Join-Path $steamRoot "Tools"

$epicRoot    = Join-Path $stageRoot "Epic"
$epicX64     = Join-Path $epicRoot  "x64"
$epicX86     = Join-Path $epicRoot  "x86"

foreach ($d in @($steamSet64, $steamSet86, $steamTools, $epicX64, $epicX86)) {
    New-Item -ItemType Directory -Path $d -Force | Out-Null
}

function Copy-RequiredFile([string]$SrcRel, [string]$DstDir, [string]$DstName = "") {
    $src = Join-Path $relRoot $SrcRel
    if (-not (Test-Path -LiteralPath $src)) {
        throw "Required build artifact missing: $src"
    }
    $target = if ([string]::IsNullOrWhiteSpace($DstName)) {
        Join-Path $DstDir (Split-Path $src -Leaf)
    } else {
        Join-Path $DstDir $DstName
    }
    Copy-Item -LiteralPath $src -Destination $target -Force
}

function Copy-OptionalFile([string]$SrcRel, [string]$DstDir) {
    $src = Join-Path $relRoot $SrcRel
    if (Test-Path -LiteralPath $src) {
        Copy-Item -LiteralPath $src -Destination (Join-Path $DstDir (Split-Path $src -Leaf)) -Force
    }
}

# ==================== 1. STEAM FOLDER (Graphical Shift+Tab Overlay Ready) ====================
Copy-RequiredFile "experimental\x64\steam_api64.dll" $steamX64
Copy-OptionalFile "experimental\x64\steamclient64.dll" $steamX64
Copy-OptionalFile "steamclient_experimental\GameOverlayRenderer64.dll" $steamX64

Copy-RequiredFile "experimental\x86\steam_api.dll" $steamX86
Copy-OptionalFile "experimental\x86\steamclient.dll" $steamX86
Copy-OptionalFile "steamclient_experimental\GameOverlayRenderer.dll" $steamX86

Copy-OptionalFile "tools\steamem_launcher\AnyEm_x64.exe" $steamRoot
Copy-OptionalFile "tools\steamem_launcher\AnyEm_x86.exe" $steamRoot
Copy-OptionalFile "tools\generate_interfaces\generate_interfaces_x64.exe" $steamTools
Copy-OptionalFile "tools\generate_interfaces\generate_interfaces_x86.exe" $steamTools
Copy-OptionalFile "tools\lobby_connect\lobby_connect_x64.exe" $steamTools
Copy-OptionalFile "tools\lobby_connect\lobby_connect_x86.exe" $steamTools

$utf8NoBom = New-Object System.Text.UTF8Encoding($false)

$overlayIni = @(
    "[overlay::general]",
    "enable_experimental_overlay=1",
    ""
) -join "`r`n"

$userIni = @(
    "[user::general]",
    "account_name=Player",
    "# Set language=persian for full RTL Persian UI, or language=english",
    "language=persian",
    ""
) -join "`r`n"

foreach ($setDir in @($steamSet64, $steamSet86)) {
    [System.IO.File]::WriteAllText((Join-Path $setDir "configs.overlay.ini"), $overlayIni, $utf8NoBom)
    [System.IO.File]::WriteAllText((Join-Path $setDir "configs.user.ini"), $userIni, $utf8NoBom)
}

$steamReadme = @(
    "======================================================================",
    "   AnyEm - Ready-to-Use Steamworks Emulator (with Graphical UI)",
    "======================================================================",
    "",
    "Quick Install (Drop & Replace):",
    "  1. Back up the game's original steam_api64.dll (or steam_api.dll).",
    "  2. For 64-bit games: copy everything inside Steam\x64\ next to the",
    "     game's original steam_api64.dll and choose Replace.",
    "     For 32-bit games: copy everything inside Steam\x86\ next to the",
    "     game's original steam_api.dll and choose Replace.",
    "  3. Edit steam_settings\configs.user.ini to set a unique account_name",
    "     on each PC (or change it inside the game via Shift + Tab -> Settings).",
    "  4. Launch the game and press Shift + Tab to open the graphical overlay",
    "     (Friends, Direct LAN/VPN IP discovery, Achievements, Screenshots).",
    "  * Note: For older games that require steam_interfaces.txt, drag the",
    "    backed-up original steam_api(64).dll onto Tools\generate_interfaces",
    "    and place the generated steam_interfaces.txt into steam_settings\.",
    "",
    "----------------------------------------------------------------------",
    "راهنمای سریع نصب استیم (با رابط گرافیکی داخل بازی Shift + Tab):",
    "  ۱. از فایل اصلی بازی (steam_api64.dll یا steam_api.dll) بکاپ بگیرید.",
    "  ۲. برای بازی‌های ۶۴ بیتی تمام محتویات پوشه Steam\x64 (شامل پوشه",
    "     steam_settings) را کنار فایل اصلی بازی کپی و Replace کنید.",
    "     برای بازی‌های ۳۲ بیتی محتویات پوشه Steam\x86 را کپی و Replace کنید.",
    "  ۳. وارد بازی شوید و کلید Shift + Tab را بزنید تا پنل گرافیکی باز شود.",
    "     از تب تنظیمات یک نام کاربری متفاوت انتخاب کنید و در تب شبکه (Network)",
    "     آدرس IP شبکه/VPN دوستتان را وارد نمایید.",
    "======================================================================",
    ""
) -join "`r`n"
[System.IO.File]::WriteAllText((Join-Path $steamRoot "README.txt"), $steamReadme, $utf8NoBom)

# ==================== 2. EPIC FOLDER (EOS + PROS + Polished EpicLAN Launcher) ====================
Copy-RequiredFile "epic\EpicLAN_x64.exe" $epicRoot
Copy-OptionalFile "epic\EpicLAN_x86.exe" $epicRoot
Copy-RequiredFile "epic\x64\EOSSDK-Win64-Shipping.dll" $epicX64
Copy-OptionalFile "epic\x64\pros.sdk.x64.dll" $epicX64
Copy-RequiredFile "epic\x86\EOSSDK-Win32-Shipping.dll" $epicX86

$setupModio = @'
@echo off
chcp 65001 >nul
title Epic LAN - Mod.io Mod Browser Setup
set "MODIO_BAT_SELF=%~f0"
powershell -NoProfile -ExecutionPolicy Bypass -Command "$c = [System.IO.File]::ReadAllText($env:MODIO_BAT_SELF, [System.Text.Encoding]::UTF8); $m = '#__PS_' + 'BODY__'; $i = $c.IndexOf($m); if ($i -lt 0) { throw 'Script marker not found' }; Invoke-Expression $c.Substring($i + $m.Length)"
set "MODIO_EXIT=%ERRORLEVEL%"
echo.
pause
exit /b %MODIO_EXIT%

#__PS_BODY__
$ErrorActionPreference = 'Stop'
Write-Host '======================================================================' -ForegroundColor Cyan
Write-Host '   Epic LAN - Optional Mod.io Mod Browser Setup (SnowRunner, etc.)' -ForegroundColor Cyan
Write-Host '======================================================================' -ForegroundColor Cyan
Write-Host ''
Write-Host '  1. Sign in free at:  https://mod.io/me/access' -ForegroundColor Yellow
Write-Host '  2. Under [API Access], copy your 32-char API Key.'
Write-Host '  3. Under [OAuth 2 Management], create a Read + Write Access Token.'
Write-Host ''
$dir = Join-Path $env:APPDATA 'SteamEM'
if (-not (Test-Path -LiteralPath $dir)) { New-Item -ItemType Directory -Path $dir -Force | Out-Null }
$ini = Join-Path $dir 'modio.ini'
$apiKey = (Read-Host 'Paste your Mod.io API Key (leave empty to cancel)')
if ($null -eq $apiKey) { $apiKey = '' }
$apiKey = $apiKey.Trim().Trim('"', "'")
if ([string]::IsNullOrWhiteSpace($apiKey)) {
    Write-Host 'Cancelled - modio.ini was not changed.' -ForegroundColor Yellow
    exit 0
}
$token = (Read-Host 'Paste your Mod.io OAuth 2 Access Token (Read+Write)')
if ($null -eq $token) { $token = '' }
$token = $token.Trim().Trim('"', "'")
$lines = @('[modio]', ('api_key=' + $apiKey))
if (-not [string]::IsNullOrWhiteSpace($token)) { $lines += ('access_token=' + $token) }
[System.IO.File]::WriteAllText($ini, ($lines -join "`r`n") + "`r`n", (New-Object System.Text.UTF8Encoding($false)))
Write-Host ''
Write-Host ('[OK] Saved Mod.io credentials to: ' + $ini) -ForegroundColor Green
'@
[System.IO.File]::WriteAllText((Join-Path $epicRoot "Setup_Modio.bat"), $setupModio, $utf8NoBom)

$epicReadme = @(
    "======================================================================",
    "   AnyEm (Epic LAN) - Offline Epic Online Services (EOS) & PROS Emulator",
    "======================================================================",
    "",
    "Method A - Automatic Setup & Launch via EpicLAN Launcher (Recommended):",
    "  1. Keep EpicLAN_x64.exe next to the x64\ and x86\ folders.",
    "  2. Run EpicLAN_x64.exe, set a unique Player Nickname in the top-right",
    "     bar on each PC, and click Save.",
    "  3. If playing over VPN (Radmin, ZeroTier, Tailscale, WireGuard), open",
    "     'Peers & VPN' and add your friend's VPN IPv4 address.",
    "  4. In 'Game Library', click 'Pick .EXE' (or 'Scan Folder'), choose the",
    "     game's main executable, and click 'Launch Game'.",
    "     (EpicLAN automatically backs up original DLLs as *.original.dll,",
    "      deploys EOSSDK & PROS, and passes -EpicPortal auth parameters.)",
    "",
    "Method B - Manual DLL Drop & Replace:",
    "  - Copy x64\EOSSDK-Win64-Shipping.dll (or x86\EOSSDK-Win32-Shipping.dll",
    "    for 32-bit games) over the game's original EOSSDK DLL.",
    "  - For PROS / Hydra5 games (such as SnowRunner), also replace",
    "    pros.sdk.x64.dll from x64\ and launch via EpicLAN_x64.exe.",
    "",
    "----------------------------------------------------------------------",
    "راهنمای سریع شبیه‌ساز و لانچر اپیک (Epic LAN):",
    "  ۱. فایل EpicLAN_x64.exe را اجرا کنید (پوشه‌های x64 و x86 کنارش بمانند).",
    "  ۲. از کادر بالا-راست (PLAYER) برای هر بازیکن یک نام متفاوت ذخیره کنید.",
    "  ۳. در صورت استفاده از VPN، از بخش Peers & VPN آی‌پی دوستتان را اضافه کنید.",
    "  ۴. فایل اجرایی اصلی بازی را با Pick .EXE انتخاب کرده و Launch Game را بزنید",
    "     (بکاپ فایل‌های اصلی و جایگزینی EOSSDK / PROS کاملاً خودکار انجام می‌شود).",
    "  * برای فعال‌سازی Mod Browser در SnowRunner کافی است یک‌بار فایل",
    "    Setup_Modio.bat را اجرا نمایید.",
    "======================================================================",
    ""
) -join "`r`n"
[System.IO.File]::WriteAllText((Join-Path $epicRoot "README.txt"), $epicReadme, $utf8NoBom)

# ==================== 3. CREATE ZIP ARCHIVE ====================
$outParent = [System.IO.Path]::GetDirectoryName($outZipPath)
if (-not (Test-Path -LiteralPath $outParent)) {
    New-Item -ItemType Directory -Path $outParent -Force | Out-Null
}
if (Test-Path -LiteralPath $outZipPath) {
    Remove-Item -LiteralPath $outZipPath -Force
}

[System.IO.Compression.ZipFile]::CreateFromDirectory(
    $stageRoot,
    $outZipPath,
    [System.IO.Compression.CompressionLevel]::Optimal,
    $false
)

Remove-Item -LiteralPath $stageRoot -Recurse -Force

if (-not [string]::IsNullOrWhiteSpace($ExtraCopyZip)) {
    $extraPath = if ([System.IO.Path]::IsPathRooted($ExtraCopyZip)) { $ExtraCopyZip } else { Join-Path $repoRoot $ExtraCopyZip }
    $extraParent = [System.IO.Path]::GetDirectoryName($extraPath)
    if (-not (Test-Path -LiteralPath $extraParent)) {
        New-Item -ItemType Directory -Path $extraParent -Force | Out-Null
    }
    Copy-Item -LiteralPath $outZipPath -Destination $extraPath -Force
}

$zipSize = (Get-Item -LiteralPath $outZipPath).Length
Write-Host ("[PACKAGE] AnyEm Steam + Epic bundle created: {0} ({1:N0} bytes)" -f $outZipPath, $zipSize)
