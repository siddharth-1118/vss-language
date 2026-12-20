$ErrorActionPreference = "Stop"
$root = (Resolve-Path (Join-Path $PSScriptRoot "..\..\..")).Path
Push-Location $root
try {
    $vss = ".\vss\vss.exe"

    Write-Host "[1/6] Synthesizing 48kHz stereo soundtracks in VSS..."
    $env:VSS_FILM_MODE = "audio"
    & $vss run examples/flagship/vss_launch_film/main.vss

    Write-Host "[2/6] Rendering social media still assets in VSS..."
    $env:VSS_FILM_MODE = "stills"
    & $vss run examples/flagship/vss_launch_film/main.vss

    Write-Host "[3/6] Rendering 9:16 (1080x1920) 45s master..."
    $env:VSS_FILM_FORMAT = "9x16"; $env:VSS_FILM_MODE = "full"; $env:VSS_FILM_PREVIEW = "0"
    & $vss run examples/flagship/vss_launch_film/main.vss

    Write-Host "[4/6] Rendering 16:9 (1920x1080) 45s master..."
    $env:VSS_FILM_FORMAT = "16x9"; $env:VSS_FILM_MODE = "full"; $env:VSS_FILM_PREVIEW = "0"
    & $vss run examples/flagship/vss_launch_film/main.vss

    Write-Host "[5/6] Rendering 4:5 (1080x1350) 45s master..."
    $env:VSS_FILM_FORMAT = "4x5"; $env:VSS_FILM_MODE = "full"; $env:VSS_FILM_PREVIEW = "0"
    & $vss run examples/flagship/vss_launch_film/main.vss

    Write-Host "[6/6] Rendering 15s and 8s teasers (9:16)..."
    $env:VSS_FILM_FORMAT = "9x16"; $env:VSS_FILM_MODE = "teaser15"; $env:VSS_FILM_PREVIEW = "0"
    & $vss run examples/flagship/vss_launch_film/main.vss
    $env:VSS_FILM_FORMAT = "9x16"; $env:VSS_FILM_MODE = "teaser8"; $env:VSS_FILM_PREVIEW = "0"
    & $vss run examples/flagship/vss_launch_film/main.vss
} finally {
    Pop-Location
}
