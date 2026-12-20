# VSS Windows x64 Installer Script (HTTPS + SHA256 verified)
param(
    [string]$Version = "3.4.0-phase17-rc2",
    [string]$InstallDir = "$env:LOCALAPPDATA\VSS"
)

$ErrorActionPreference = "Stop"
$baseUrl = "https://github.com/siddharth-1118/vss-language/releases/download/v$Version"
$archive = "vss-$Version-windows-x64.zip"
$archiveUrl = "$baseUrl/$archive"
$sumsUrl = "$baseUrl/SHA256SUMS.txt"

$tmpDir = Join-Path ([System.IO.Path]::GetTempPath()) ("vss_install_" + [guid]::NewGuid().ToString("N"))
New-Item -ItemType Directory -Path $tmpDir -Force | Out-Null

try {
    [Net.ServicePointManager]::SecurityProtocol = [Net.SecurityProtocolType]::Tls12
    Write-Host "[*] Downloading VSS $Version (windows-x64)..." -ForegroundColor Cyan
    $zipPath = Join-Path $tmpDir $archive
    $sumsPath = Join-Path $tmpDir "SHA256SUMS.txt"
    Invoke-WebRequest -Uri $archiveUrl -OutFile $zipPath -ErrorAction Stop
    Invoke-WebRequest -Uri $sumsUrl -OutFile $sumsPath -ErrorAction Stop

    $expectedLine = Get-Content $sumsPath | Where-Object { $_ -match "\s+$([regex]::Escape($archive))$" } | Select-Object -First 1
    if (-not $expectedLine) {
        throw "Checksum entry for $archive not found in SHA256SUMS.txt"
    }
    $expectedSha = ($expectedLine -split "\s+")[0].ToLower()
    $actualSha = (Get-FileHash -Path $zipPath -Algorithm SHA256).Hash.ToLower()
    if ($actualSha -ne $expectedSha) {
        throw "SHA256 mismatch for $archive (expected $expectedSha, got $actualSha)"
    }
    Write-Host "[+] SHA256 verified ($actualSha)." -ForegroundColor Green

    New-Item -ItemType Directory -Path $InstallDir -Force | Out-Null
    Expand-Archive -Path $zipPath -DestinationPath $InstallDir -Force

    $userPath = [Environment]::GetEnvironmentVariable("PATH", "User")
    if ($userPath -notlike "*$InstallDir*") {
        $newPath = if ($userPath) { "$userPath;$InstallDir" } else { $InstallDir }
        [Environment]::SetEnvironmentVariable("PATH", $newPath, "User")
        $env:PATH += ";$InstallDir"
    }

    Write-Host "[+] VSS $Version installed to $InstallDir" -ForegroundColor Green
    Write-Host "    Restart your terminal (or use current session) and run: vss version; vss doctor"
} finally {
    Remove-Item -Recurse -Force -ErrorAction SilentlyContinue $tmpDir
}
