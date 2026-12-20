$ErrorActionPreference = "Stop"
$root = (Resolve-Path (Join-Path $PSScriptRoot "..")).Path
$vssExe = Join-Path $root "vss\vss.exe"

if (-not (Test-Path $vssExe)) {
    throw "Missing $vssExe"
}

Write-Host "=== 1. Verifying Version & Target Info ==="
& $vssExe version
if ($LASTEXITCODE -ne 0) { throw "vss version failed" }
& $vssExe target-info
if ($LASTEXITCODE -ne 0) { throw "vss target-info failed" }

Write-Host "`n=== 2. Verifying Deterministic Package Resolution (5 contexts) ==="
$tmpBase = Join-Path ([System.IO.Path]::GetTempPath()) ("vss_pkg_test_" + [System.Guid]::NewGuid().ToString("N"))
New-Item -ItemType Directory -Force -Path $tmpBase | Out-Null

try {
    $dbCheckScript = @'
grab database
make fn becomes database.execute_params
say "PKG_OK"
'@

    # Context 1: Repo root
    $scriptRoot = Join-Path $tmpBase "check_db.vss"
    Set-Content -Path $scriptRoot -Value $dbCheckScript -Encoding ASCII
    Push-Location $root
    $out = (& $vssExe run $scriptRoot 2>&1 | Out-String).Trim()
    Pop-Location
    if ($LASTEXITCODE -ne 0 -or $out -notmatch "PKG_OK") { throw "Context 1 (repo root) failed: $out" }
    Write-Host "  [PASS] Context 1: Repo root"

    # Context 2: vss/ directory
    Push-Location (Join-Path $root "vss")
    $out = (& $vssExe run $scriptRoot 2>&1 | Out-String).Trim()
    Pop-Location
    if ($LASTEXITCODE -ne 0 -or $out -notmatch "PKG_OK") { throw "Context 2 (vss/) failed: $out" }
    Write-Host "  [PASS] Context 2: vss/"

    # Context 3: Separate temporary directory
    $extDir = Join-Path $tmpBase "external_cwd"
    New-Item -ItemType Directory -Force -Path $extDir | Out-Null
    Push-Location $extDir
    $out = (& $vssExe run $scriptRoot 2>&1 | Out-String).Trim()
    Pop-Location
    if ($LASTEXITCODE -ne 0 -or $out -notmatch "PKG_OK") { throw "Context 3 (external temp dir) failed: $out" }
    Write-Host "  [PASS] Context 3: External temp dir"

    # Context 4: Installed distribution layout
    $distDir = Join-Path $tmpBase "dist_layout"
    New-Item -ItemType Directory -Force -Path (Join-Path $distDir "packages") | Out-Null
    Copy-Item $vssExe (Join-Path $distDir "vss.exe")
    Copy-Item (Join-Path $root "packages\*.vss") (Join-Path $distDir "packages\")
    Push-Location $extDir
    $out = (& (Join-Path $distDir "vss.exe") run $scriptRoot 2>&1 | Out-String).Trim()
    Pop-Location
    if ($LASTEXITCODE -ne 0 -or $out -notmatch "PKG_OK") { throw "Context 4 (dist layout) failed: $out" }
    Write-Host "  [PASS] Context 4: Installed distribution layout"

    # Context 5: Project using local .vss_modules dependency
    $projDir = Join-Path $tmpBase "local_proj"
    New-Item -ItemType Directory -Force -Path (Join-Path $projDir ".vss_modules") | Out-Null
    Set-Content -Path (Join-Path $projDir ".vss_modules\custom_mod.vss") -Value "task ping`n    send `"LOCAL_MOD_OK`"`nfinish" -Encoding ASCII
    Set-Content -Path (Join-Path $projDir "main.vss") -Value "grab custom_mod`nsay custom_mod.ping()" -Encoding ASCII
    Push-Location $projDir
    $out = (& $vssExe run "main.vss" 2>&1 | Out-String).Trim()
    Pop-Location
    if ($LASTEXITCODE -ne 0 -or $out -notmatch "LOCAL_MOD_OK") { throw "Context 5 (local .vss_modules) failed: $out" }
    Write-Host "  [PASS] Context 5: Project using local .vss_modules"
} finally {
    Remove-Item -Recurse -Force -ErrorAction SilentlyContinue $tmpBase
}

Write-Host "`nALL PHASE 17.1 VERIFICATION CHECKS PASSED!"
