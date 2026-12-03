#!/usr/bin/env pwsh

# This script will download binary plugins from the kimageformats-binaries repository using Github's API.

$pluginNames = "qtapng", "kimageformats"

# The release the archives come from, each archive's name and its SHA-256 are pinned in one place,
# dist/notices-upstream.json ("plugins"), which the macOS builds' open source notices are checked
# against (dist/scripts/check-notices.py). The release ("cont") is rebuilt in place, so an archive
# that isn't listed there, or whose SHA-256 differs, is refused. The macOS and Windows archives
# were built by jurplel/kimageformats-binaries at commit 2a9c7ab on 2025-06-07; the two
# ubuntu-20.04 archives were uploaded on 2025-02-28 by an earlier commit and haven't changed since.
$upstreamPath = Join-Path $PSScriptRoot '..' 'notices-upstream.json'
$upstream = Get-Content -Raw -Path $upstreamPath | ConvertFrom-Json
$release = $upstream.plugins.release
$pinnedArchives = $upstream.plugins.archives
if (-not $release -or -not $release.EndsWith('/') -or -not $pinnedArchives) {
    throw "$upstreamPath pins no plugin release and archives"
}

$qtVersion = [version](qmake -query QT_VERSION)
Write-Host "Detected Qt Version $qtVersion"

# Qt version availability and runner names are assumed.
if ($IsWindows) {
    $imageName = "windows-2022"
} elseif ($IsMacOS) {
    $imageName = $qtVersion -lt [version]'6.5.3' ? "macos-13" : "macos-14"
} else {
    $imageName = "ubuntu-20.04"
}

if ($pluginNames.count -eq 0) {
    Write-Host "the pluginNames array is empty."
}

foreach ($pluginName in $pluginNames) {
    $qtArch = $env:qtArch ? "-$env:qtArch" : ''
    $artifactName = "$pluginName-$imageName-$qtVersion$qtArch.zip"

    $pin = $pinnedArchives.PSObject.Properties[$artifactName]
    if (-not $pin) {
        throw "No pinned SHA-256 for $artifactName; check the archive and add it to $upstreamPath"
    }
    $expected = $pin.Value
    $downloadUrl = "$release$artifactName"

    Write-Host "Downloading $downloadUrl"
    Invoke-WebRequest -URI $downloadUrl -OutFile $artifactName
    $actual = (Get-FileHash -Algorithm SHA256 $artifactName).Hash.ToLowerInvariant()
    if ($actual -ne $expected) {
        throw "$artifactName has SHA-256 $actual, not the pinned $expected; the release was rebuilt, so check the new archive before pinning it"
    }
    Write-Host "SHA-256 $actual matches"
    Expand-Archive $artifactName -DestinationPath $pluginName
    Remove-Item $artifactName
}

if ($IsWindows) {
    $out_frm = "bin"
    $out_imf = "bin/imageformats"
} elseif ($IsMacOS) {
    $out_frm = "bin/Bom.app/Contents/Frameworks"
    $out_imf = "bin/Bom.app/Contents/PlugIns/imageformats"
} else {
    $out_frm = "bin/appdir/usr/lib"
    $out_imf = "bin/appdir/usr/plugins/imageformats"
}

New-Item -Type Directory -Path "$out_frm" -Force
New-Item -Type Directory -Path "$out_imf" -Force

function MoveLibraries($category, $destDir, $files) {
    foreach ($file in $files) {
        Write-Host "${category}: $($file.Name)"
        Move-Item -Path $file.FullName -Destination $destDir
    }
}

# Deploy QtApng
if ($pluginNames -contains 'qtapng') {
    Write-Host "`nDeploying QtApng:"
    MoveLibraries 'imf' $out_imf (Get-ChildItem "qtapng/QtApng/output")
}

# Deploy KImageFormats
if ($pluginNames -contains 'kimageformats') {
    Write-Host "`nDeploying KImageFormats:"
    MoveLibraries 'imf' $out_imf (Get-ChildItem "kimageformats/kimageformats/output" -Filter "kimg_*")
    MoveLibraries 'frm' $out_frm (Get-ChildItem "kimageformats/kimageformats/output")
}

Write-Host ''
