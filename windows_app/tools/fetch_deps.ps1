# Download third-party dependencies for the Windows app (both MIT licensed).
#
#   1) ONNX Runtime 1.32.0 (Microsoft.ML.OnnxRuntime NuGet, MIT)
#      https://www.nuget.org/packages/Microsoft.ML.OnnxRuntime/1.32.0
#   2) YuNet face detector face_detection_yunet_2026may.onnx (OpenCV Zoo, MIT)
#      https://github.com/opencv/opencv_zoo/tree/main/models/face_detection_yunet
#
# Usage: powershell -ExecutionPolicy Bypass -File windows_app\tools\fetch_deps.ps1
# NOTE: keep this file ASCII-only (Windows PowerShell 5.1 reads .ps1 as ANSI without BOM).

$ErrorActionPreference = 'Stop'

$root = Split-Path -Parent $PSScriptRoot          # windows_app
$tp = Join-Path $root 'third_party\onnxruntime'
$models = Join-Path $root 'models'
$tmp = Join-Path $env:TEMP 'camera_mask_deps'

New-Item -ItemType Directory -Force -Path $tp | Out-Null
New-Item -ItemType Directory -Force -Path $models | Out-Null
New-Item -ItemType Directory -Force -Path $tmp | Out-Null

$ortVersion = '1.32.0'
$nupkgUrl = "https://api.nuget.org/v3-flatcontainer/microsoft.ml.onnxruntime/$ortVersion/microsoft.ml.onnxruntime.$ortVersion.nupkg"
$nupkg = Join-Path $tmp "microsoft.ml.onnxruntime.$ortVersion.nupkg"

if (-not (Test-Path $nupkg)) {
    Write-Host "Downloading ONNX Runtime $ortVersion ..."
    Invoke-WebRequest -Uri $nupkgUrl -OutFile $nupkg -TimeoutSec 600
}

$extract = Join-Path $tmp "ort_$ortVersion"
if (Test-Path $extract) { Remove-Item -Recurse -Force $extract }
$zip = Join-Path $tmp "ort_$ortVersion.zip"
Copy-Item $nupkg $zip -Force
Expand-Archive -Path $zip -DestinationPath $extract -Force

# Keep only what the C++ build needs: headers + win-x64 native libs.
$incSrc = Join-Path $extract 'build\native\include'
$libSrc = Join-Path $extract 'runtimes\win-x64\native'
if (-not (Test-Path $incSrc) -or -not (Test-Path $libSrc)) {
    throw "Unexpected NuGet layout: $extract"
}
$incDst = Join-Path $tp 'include'
$libDst = Join-Path $tp 'lib'
if (Test-Path $incDst) { Remove-Item -Recurse -Force $incDst }
if (Test-Path $libDst) { Remove-Item -Recurse -Force $libDst }
Copy-Item -Recurse $incSrc $incDst
New-Item -ItemType Directory -Force -Path $libDst | Out-Null
Get-ChildItem $libSrc -File | ForEach-Object { Copy-Item $_.FullName $libDst -Force }

$yunetUrl = 'https://media.githubusercontent.com/media/opencv/opencv_zoo/main/models/face_detection_yunet/face_detection_yunet_2026may.onnx'
$yunet = Join-Path $models 'face_detection_yunet_2026may.onnx'
if (-not (Test-Path $yunet)) {
    Write-Host 'Downloading YuNet model ...'
    Invoke-WebRequest -Uri $yunetUrl -OutFile $yunet -TimeoutSec 600
}

$licenseUrl = 'https://raw.githubusercontent.com/opencv/opencv_zoo/main/models/face_detection_yunet/LICENSE'
$license = Join-Path $models 'LICENSE_yunet.txt'
if (-not (Test-Path $license)) {
    Invoke-WebRequest -Uri $licenseUrl -OutFile $license -TimeoutSec 120
}

Write-Host 'Done.'
Get-ChildItem $tp -Recurse -File | Select-Object -First 12 FullName, Length | Format-Table -AutoSize
Get-ChildItem $models -File | Select-Object FullName, Length | Format-Table -AutoSize
