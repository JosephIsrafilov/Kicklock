.\build_release.bat
if ($LASTEXITCODE -ne 0) {
    Write-Host "Build failed!"
    exit $LASTEXITCODE
}
$vst3Path = ".\build-release\KickLock_artefacts\Release\VST3\KickLock.vst3"
if (Test-Path $vst3Path) {
    Write-Host "This local helper creates an internal unsigned diagnostic archive only; it is not a release artifact."
    $cmake = Get-Content -LiteralPath ".\CMakeLists.txt" -Raw
    $version = [regex]::Match($cmake, '(?m)^project\(KickLock VERSION (\d+\.\d+\.\d+)\)$')
    if (-not $version.Success) { throw "KickLock's project version was not found." }
    $zipPath = ".\KickLock-v$($version.Groups[1].Value)-internal-unsigned.zip"
    if (Test-Path $zipPath) { Remove-Item $zipPath }
    Compress-Archive -Path $vst3Path -DestinationPath $zipPath
    Write-Host "Successfully created $zipPath"
} else {
    Write-Host "Could not find $vst3Path"
}
