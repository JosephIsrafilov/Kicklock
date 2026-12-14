param(
    [Parameter(Mandatory)][string]$BuildDir,
    [Parameter(Mandatory)][string]$OutputZip
)
$ErrorActionPreference = 'Stop'
$release = Join-Path $BuildDir 'KickLock_artefacts/Release'
$standalone = Get-Item -LiteralPath (Join-Path $release 'Standalone/KickLock.exe')
if ($standalone.Length -le 0) { throw 'Empty Standalone executable' }

$temp = [IO.Directory]::CreateTempSubdirectory('kicklock-')
try {
    $archive = Join-Path $temp.FullName 'package.zip'
    $extract = Join-Path $temp.FullName 'extracted'
    $bundle = Join-Path $release 'VST3/KickLock.vst3'
    Compress-Archive -LiteralPath $bundle, 'README.md', 'CHANGELOG.md' -DestinationPath $archive
    Expand-Archive -LiteralPath $archive -DestinationPath $extract
    $bundles = @(Get-ChildItem -LiteralPath $extract -Recurse -Directory -Filter 'KickLock.vst3')
    if ($bundles.Count -ne 1) { throw "Expected one KickLock.vst3 bundle, found $($bundles.Count)" }
    foreach ($file in 'KickLock.vst3/Contents/x86_64-win/KickLock.vst3', 'README.md', 'CHANGELOG.md') {
        $item = Get-Item -LiteralPath (Join-Path $extract $file)
        if ($item.PSIsContainer -or $item.Length -le 0) { throw "Invalid ZIP entry: $file" }
    }
    Copy-Item -LiteralPath $archive -Destination $OutputZip -Force
    $message = "Verified Windows Standalone and VST3 ZIP: $OutputZip"
    Write-Host $message
    if ($env:GITHUB_STEP_SUMMARY) { Add-Content -LiteralPath $env:GITHUB_STEP_SUMMARY -Value "- $message" }
} finally {
    $temp.Delete($true)
}
