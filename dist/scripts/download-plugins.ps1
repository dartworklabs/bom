#!/usr/bin/env pwsh

# This script will download binary plugins from the kimageformats-binaries repository using Github's API.

$pluginNames = "qtapng", "kimageformats"

# The release the archives come from ("cont") is rebuilt in place, so each archive the builds use
# is pinned to the SHA-256 it has now. The macOS and Windows archives were built by
# jurplel/kimageformats-binaries at commit 2a9c7ab on 2025-06-07; the two ubuntu-20.04 archives
# were uploaded on 2025-02-28 by an earlier commit and haven't changed since. The macOS builds'
# notices (resources/notices/notices.json) name the same archives and checksums, and
# dist/scripts/check-notices.py checks the two agree. A new archive needs its checksum here and,
# for macOS, its notices and dist/notices-upstream.json.
$pinnedSha256 = @{
    'kimageformats-macos-14-6.8.3.zip' = 'fc30f3049dd451b5a91c7290635963ca9b4986c528879ca976a1c1be9577219c'
    'qtapng-macos-14-6.8.3.zip' = 'd77f9cb4871319bb8c84b63d74953eeb5726b050dcaf97d1128d23f1d9857ab5'
    'kimageformats-macos-13-5.15.2.zip' = 'ba74815fe94760f7596953b76d2189436d4f0e73ac30cd4c1b7b554ec4d896f2'
    'qtapng-macos-13-5.15.2.zip' = '2e4d36d4596f494fb74853e7cae0e756df8d8c55e8c7441df55c2cc444d24597'
    'kimageformats-windows-2022-6.8.3-win64_msvc2022_64.zip' = 'e783264f08b1145b35410d44d293d663610042b6889f8344081b6a4b1f212dd3'
    'qtapng-windows-2022-6.8.3-win64_msvc2022_64.zip' = 'a2c9237800e3622f2f8abed3d6064770f01f2e8b6d53b082ed7d4605e2be2576'
    'kimageformats-windows-2022-6.8.3-win64_msvc2022_arm64_cross_compiled.zip' = '0f365fe69cfae02253703f4061d2e5bbe57a359198b5f424828c62703ea0eb07'
    'qtapng-windows-2022-6.8.3-win64_msvc2022_arm64_cross_compiled.zip' = 'ad491cca04eb472017e31274084a6541f8acf97fa25d1c3c2f83d688783fc64e'
    'kimageformats-windows-2022-5.15.2-win32_msvc2019.zip' = 'f046f088c47959d71064962d57fda128b1a13cc8742a7cb39f55b9b55e0daac8'
    'qtapng-windows-2022-5.15.2-win32_msvc2019.zip' = '3b9914d59d6fdeec46f6539c03a7b8612798b46f4f5f291fba81b9864e097cc5'
    'kimageformats-ubuntu-20.04-5.15.2.zip' = '19ab9c61b871f5cb09308949b89d6cd48835ad26938d33cf684569b8aa316318'
    'qtapng-ubuntu-20.04-5.15.2.zip' = '62e63dfce1b03a1d64769e4eabb543a71a97377ab1da5ecd82ed61805a7ca275'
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

$binaryBaseUrl = "https://github.com/jurplel/kimageformats-binaries/releases/download/cont"

if ($pluginNames.count -eq 0) {
    Write-Host "the pluginNames array is empty."
}

foreach ($pluginName in $pluginNames) {
    $qtArch = $env:qtArch ? "-$env:qtArch" : ''
    $artifactName = "$pluginName-$imageName-$qtVersion$qtArch.zip"
    $downloadUrl = "$binaryBaseUrl/$artifactName"

    $expected = $pinnedSha256[$artifactName]
    if (-not $expected) {
        throw "No pinned SHA-256 for $artifactName; check the archive and add its checksum to download-plugins.ps1"
    }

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
