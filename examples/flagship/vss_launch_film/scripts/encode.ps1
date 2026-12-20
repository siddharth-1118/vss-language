$ErrorActionPreference = "Stop"
$ff = "$env:LOCALAPPDATA\ffmpeg\ffmpeg.exe"
if (-not (Test-Path $ff)) { $ff = "ffmpeg" }
$out = "examples/flagship/vss_launch_film/output"

function Encode-Muxed($framesDir, $wavPath, $outMp4) {
    & $ff -y -framerate 30 -i "$framesDir/frame_%04d.bmp" -i $wavPath `
        -c:v libx264 -pix_fmt yuv420p -crf 17 -preset medium -r 30 `
        -c:a aac -b:a 192k -ar 48000 -movflags +faststart -shortest $outMp4
}

Encode-Muxed "$out/frames_9x16_full" "$out/soundtrack_45s.wav" "$out/VSS_Built_To_Resume_9x16.mp4"
Encode-Muxed "$out/frames_16x9_full" "$out/soundtrack_45s.wav" "$out/VSS_Built_To_Resume_16x9.mp4"
Encode-Muxed "$out/frames_4x5_full" "$out/soundtrack_45s.wav" "$out/VSS_Built_To_Resume_4x5.mp4"
Encode-Muxed "$out/frames_9x16_full" "$out/soundtrack_45s.wav" "$out/VSS_Built_To_Resume_No_Voice.mp4"
Encode-Muxed "$out/frames_9x16_teaser15" "$out/soundtrack_15s.wav" "$out/VSS_Built_To_Resume_Teaser_15s.mp4"
Encode-Muxed "$out/frames_9x16_teaser8" "$out/soundtrack_8s.wav" "$out/VSS_Built_To_Resume_Teaser_8s.mp4"

# Lightweight GitHub Demo GIF (540x960 @ 15fps from 9x16 master, palettegen)
& $ff -y -i "$out/VSS_Built_To_Resume_9x16.mp4" -vf "fps=15,scale=360:-1:flags=lanczos,split[s0][s1];[s0]palettegen[p];[s1][p]paletteuse" "$out/VSS_Built_To_Resume_Demo.gif"
