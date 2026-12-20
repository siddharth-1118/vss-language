# Discovers vcvars64.bat via PATH (if cl.exe is already available) or vswhere.exe.
function Get-VssVcVars64 {
    if (Get-Command cl.exe -ErrorAction SilentlyContinue) {
        return $null
    }
    $vswhere = Join-Path ${env:ProgramFiles(x86)} "Microsoft Visual Studio\Installer\vswhere.exe"
    if (Test-Path $vswhere) {
        $vsPath = & $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath 2>$null
        if ($vsPath) {
            $cand = Join-Path $vsPath "VC\Auxiliary\Build\vcvars64.bat"
            if (Test-Path $cand) { return $cand }
        }
    }
    foreach ($root in @("C:\Program Files\Microsoft Visual Studio", "C:\Program Files (x86)\Microsoft Visual Studio", "D:\Microsoft Visual Studio", "E:\microsoft visual")) {
        if (Test-Path $root) {
            $found = Get-ChildItem -Path $root -Filter "vcvars64.bat" -Recurse -ErrorAction SilentlyContinue | Select-Object -First 1
            if ($found) { return $found.FullName }
        }
    }
    throw "Could not locate Visual Studio vcvars64.bat or cl.exe on PATH."
}
