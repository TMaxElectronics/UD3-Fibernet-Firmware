<#
.SYNOPSIS
    Builds the Fibernet release firmware for the release tag HEAD is on and collects the files to upload.

.DESCRIPTION
    Windows PowerShell 5.1 or newer, git, MPLAB X (for its make and its makefile generator) and the XC32 compiler the
    project is set to. Nothing is uploaded, tagged or committed; the working tree is not changed (output goes to
    release\<version>, which is gitignored).

    1. Checks: tracked files and submodules unchanged (git status), HEAD exactly on a tag vMAJOR.MINOR.PATCH, and
       include/version_base.h says the same version.
    2. Clones the tag into a build folder (default %TEMP%\fibernet-release\<version>\UD3-Fibernet-Firmware), with the submodules at the
       commits the tag records.
    3. Writes the version header there with tools\version\gen_version.ps1 -Release and checks it says "release".
    4. Generates the makefiles of the SD bootloader project and of the firmware project and builds the firmware
       (configuration "default"; the pre-build step runs the generator again, with FIBERNET_RELEASE_BUILD=1).
    5. Checks that the image says "release" and that it is a file the Fibernet's SD bootloader can read (the same
       checks Teslaterm makes before it uploads one), copies it to release\<version>\UD3-Fibernet.hex and writes
       manifest.json (version, tag, commit, build time; per file the target, size and sha256), plus the build log.

    If the command-line build fails, the build folder stays: open it in MPLAB X, build the project there, then run
    this script again with -CollectOnly -BuildDir <that folder>.

.PARAMETER BuildDir
    Build folder (deleted and created again unless -CollectOnly). Default
    %TEMP%\fibernet-release\<version>\UD3-Fibernet-Firmware.

.PARAMETER OutDir
    Output folder. Default <repository>\release\<version>.

.PARAMETER CollectOnly
    Don't clone or build: only check and collect the files from an existing build folder.

.PARAMETER MplabX
    Folder of the MPLAB X version to use, e.g. "C:\Program Files\Microchip\MPLABX\v6.25". Default: the newest one
    under Program Files\Microchip\MPLABX.

.EXAMPLE
    git checkout v0.9.0
    powershell -NoProfile -ExecutionPolicy Bypass -File tools\release.ps1
#>
param(
    [string]$BuildDir,
    [string]$OutDir,
    [switch]$CollectOnly,
    [string]$MplabX
)

$ErrorActionPreference = 'Stop'

# what the build is for (FIBERNET_HW_TARGET in include/version_info.h) and the names of the files
$HwTarget = 'PIC32MX270F256B'
# MPLAB X names the image after the project folder: <folder>.production.hex (the application alone, which is what
# goes onto the SD card; <folder>.production.unified.hex has the SD bootloader in it as well)
$BuiltDir = 'dist\default\production'
$AssetName = 'UD3-Fibernet.hex'
# the same paths the version generator leaves out when it looks for changes
$StatusArgs = @('status', '--porcelain', '--untracked-files=no', '--ignore-submodules=untracked', '--', '.',
    ':(exclude,glob)**/nbproject/private/**', ':(exclude,glob)**/nbproject/Makefile-*', ':(exclude,glob)**/nbproject/Package-*')

function Stop-Release([string]$text) {
    Write-Host ''
    Write-Host "release: $text" -ForegroundColor Red
    exit 1
}

function Invoke-Git([string]$dir, [string[]]$gitArgs) {
    $old = $ErrorActionPreference
    $ErrorActionPreference = 'Continue'
    try {
        $out = & git -C $dir @gitArgs 2>$null
        return @{ Code = $LASTEXITCODE; Out = (($out | Out-String).Trim()) }
    } finally {
        $ErrorActionPreference = $old
    }
}

function Get-Sha256([string]$path) {
    $sha = [System.Security.Cryptography.SHA256]::Create()
    $fs = [System.IO.File]::OpenRead($path)
    try { return (($sha.ComputeHash($fs) | ForEach-Object { $_.ToString('x2') }) -join '') } finally { $fs.Dispose(); $sha.Dispose() }
}

# The checks of prepareHexForFibernet in Teslaterm (js/main/connection/bootloader/FibernetFTP.ts): what the SD
# bootloader can read. Returns an error text, or $null if the file is fine.
function Test-FibernetHex([string]$path) {
    $lines = @([System.IO.File]::ReadAllLines($path) | Where-Object { $_ -ne '' })
    if ($lines.Count -eq 0) { return 'the file is empty' }
    $offset = [uint32]0
    $startFound = $false
    $appData = 0
    for ($i = 0; $i -lt $lines.Count; $i++) {
        $line = $lines[$i]
        if ($line -notmatch '^:([0-9A-Fa-f]{2})+$' -or $line.Length -lt 11) { return "line $($i + 1) is not an Intel HEX record" }
        if ($line.Length -gt 61) { return "line $($i + 1) is too long for the bootloader (at most 25 data bytes)" }
        $n = ($line.Length - 1) / 2
        $record = New-Object byte[] $n
        $sum = 0
        for ($k = 0; $k -lt $n; $k++) {
            $record[$k] = [Convert]::ToByte($line.Substring(1 + 2 * $k, 2), 16)
            $sum += $record[$k]
        }
        $count = $record[0]
        $type = $record[3]
        if ($n -ne $count + 5) { return "line $($i + 1) has the wrong length" }
        if (($sum -band 0xff) -ne 0) { return "line $($i + 1) has a wrong checksum" }
        if ($type -eq 0) {
            $address = [uint32]($offset + ([uint32]$record[1] * 256) + $record[2])
            $inProgram = $address -ge 0x1D000000 -and $address -lt 0x1D040000
            $inBoot = $address -ge 0x1FC00000 -and $address -lt 0x1FC00C00
            if (-not $inProgram -and -not $inBoot) { return ('data at 0x{0:X8}, outside the Fibernet''s flash' -f $address) }
            if ($address -ge 0x1D000000 -and $address -lt 0x1D03C000) {
                if (($address % 4) -ne 0 -or ($count % 4) -ne 0) { return "line $($i + 1) is not aligned to 4 bytes" }
                $appData += $count
            }
            if ($address -eq 0x1D000000) { $startFound = $true }
        } elseif ($type -eq 4) {
            $offset = [uint32]((([uint32]$record[4] * 256) + $record[5]) * 65536)
        } elseif ($type -eq 1) {
            if ($i -ne $lines.Count - 1) { return 'data after the end record' }
        } else {
            return "record type $type in line $($i + 1), which the bootloader can't read"
        }
    }
    if ($lines[$lines.Count - 1] -notmatch '^:00000001FF$') { return 'no end record' }
    if (-not $startFound -or $appData -lt 1024) { return 'no firmware at 0x1D000000' }
    return $null
}

$root = [System.IO.Path]::GetFullPath((Join-Path $PSScriptRoot '..'))
if (-not (Get-Command git -ErrorAction SilentlyContinue)) { Stop-Release 'git is not on PATH.' }
if (-not (Test-Path -LiteralPath (Join-Path $root '.git'))) { Stop-Release "$root is not a git repository." }

# 1. checks in the repository
$status = Invoke-Git $root $StatusArgs
if ($status.Code -ne 0) { Stop-Release 'git status failed.' }
if ($status.Out -ne '') {
    Stop-Release "tracked files or submodules are modified; a release is built only from a clean tree (a submodule shown here has changes that are not committed, or is at another commit than the one recorded):`n$($status.Out)"
}
$tagRes = Invoke-Git $root @('describe', '--tags', '--exact-match', '--match', 'v[0-9]*', 'HEAD')
if ($tagRes.Code -ne 0 -or $tagRes.Out -eq '') {
    Stop-Release 'HEAD is not on a release tag (vMAJOR.MINOR.PATCH). Tag the release commit first, e.g. git tag -a v0.9.0 -m "Fibernet firmware 0.9.0".'
}
$tag = ($tagRes.Out -split "`r?`n")[0]
if ($tag -notmatch '^v([0-9]+\.[0-9]+\.[0-9]+)$') { Stop-Release "tag $tag is not vMAJOR.MINOR.PATCH." }
$version = $Matches[1]
$base = $null
foreach ($line in [System.IO.File]::ReadAllLines((Join-Path $root 'include\version_base.h'))) {
    if ($line -match '^#define FIBERNET_FW_BASE_VERSION "([^"]*)"') { $base = $Matches[1]; break }
}
if ($base -ne $version) {
    Stop-Release "include/version_base.h says `"$base`", the tag says $version. Set FIBERNET_FW_BASE_VERSION to `"$version`" in the release commit (and move the tag to it)."
}
$commit = (Invoke-Git $root @('rev-parse', 'HEAD')).Out
Write-Host "release: Fibernet firmware $version, tag $tag, commit $commit"

if (-not $BuildDir) { $BuildDir = Join-Path $env:TEMP "fibernet-release\$version\UD3-Fibernet-Firmware" }
if (-not $OutDir) { $OutDir = Join-Path $root "release\$version" }
$BuildDir = [System.IO.Path]::GetFullPath($BuildDir)
$OutDir = [System.IO.Path]::GetFullPath($OutDir)
New-Item -ItemType Directory -Force -Path $OutDir | Out-Null
$genH = Join-Path $BuildDir 'version_gen\version_gen.h'
$releaseHeader = "#define FIBERNET_FW_VERSION `"$([regex]::Escape($version))`""

if (-not $CollectOnly) {
    # 2. build copy of the tag
    if (Test-Path -LiteralPath $BuildDir) { Remove-Item -LiteralPath $BuildDir -Recurse -Force }
    New-Item -ItemType Directory -Force -Path (Split-Path $BuildDir) | Out-Null
    $clone = Invoke-Git $root @('clone', '--quiet', '--no-hardlinks', '--branch', $tag, $root, $BuildDir)
    if ($clone.Code -ne 0) { Stop-Release "git clone of $tag into $BuildDir failed." }
    # submodules (Modules/*): from the checked-out ones of this repository if there, else from their URL
    $subs = Invoke-Git $BuildDir @('config', '--file', '.gitmodules', '--get-regexp', '^submodule\..*\.path$')
    foreach ($line in ($subs.Out -split "`r?`n" | Where-Object { $_ })) {
        $name = ($line -split ' ', 2)[0] -replace '^submodule\.', '' -replace '\.path$', ''
        $path = ($line -split ' ', 2)[1]
        $local = Join-Path $root $path
        if (Test-Path -LiteralPath (Join-Path $local '.git')) {
            Invoke-Git $BuildDir @('config', "submodule.$name.url", $local) | Out-Null
        }
    }
    $sub = Invoke-Git $BuildDir @('-c', 'protocol.file.allow=always', 'submodule', 'update', '--init', '--recursive')
    if ($sub.Code -ne 0) {
        # the local checkout may not have the commit: the URLs from .gitmodules
        Invoke-Git $BuildDir @('submodule', 'sync', '--recursive') | Out-Null
        $sub = Invoke-Git $BuildDir @('submodule', 'update', '--init', '--recursive')
        if ($sub.Code -ne 0) { Stop-Release "git submodule update in $BuildDir failed." }
    }

    # 3. version header (release)
    if (-not (Test-Path -LiteralPath (Join-Path $BuildDir 'tools\version\gen_version.ps1'))) {
        Stop-Release "$tag has no tools\version\gen_version.ps1: it is from before version info and can't be released with this script."
    }
    $env:FIBERNET_RELEASE_BUILD = '1'
    & powershell -NoProfile -ExecutionPolicy Bypass -File (Join-Path $BuildDir 'tools\version\gen_version.ps1') -Release
    if (-not (Test-Path -LiteralPath $genH)) { Stop-Release "the generator wrote no $genH." }
    $gen = [System.IO.File]::ReadAllText($genH)
    if ($gen -notmatch '#define FIBERNET_FW_BUILD "release"' -or $gen -notmatch $releaseHeader) {
        Stop-Release "the generator did not confirm a release build:`n$gen"
    }

    # 4. build
    if (-not $MplabX) {
        $found = Get-ChildItem -Path "$env:ProgramFiles\Microchip\MPLABX" -Directory -ErrorAction SilentlyContinue |
            Where-Object { $_.Name -match '^v[0-9.]+$' -and (Test-Path -LiteralPath (Join-Path $_.FullName 'mplab_platform\bin\prjMakefilesGenerator.bat')) } |
            Sort-Object { [version]($_.Name.Substring(1)) } -Descending | Select-Object -First 1
        if ($found) { $MplabX = $found.FullName }
    }
    $manual = "Build by hand: open $BuildDir in MPLAB X, build the project (configuration default), then run`n  powershell -NoProfile -ExecutionPolicy Bypass -File tools\release.ps1 -CollectOnly -BuildDir `"$BuildDir`"`n(start MPLAB X with the environment variable FIBERNET_RELEASE_BUILD=1 set, otherwise its build says custom)"
    $generator = if ($MplabX) { Join-Path $MplabX 'mplab_platform\bin\prjMakefilesGenerator.bat' } else { '' }
    $makeDir = if ($MplabX) { Join-Path $MplabX 'gnuBins\GnuWin32\bin' } else { '' }
    if (-not $MplabX -or -not (Test-Path -LiteralPath $generator) -or -not (Test-Path -LiteralPath (Join-Path $makeDir 'make.exe'))) {
        Stop-Release "MPLAB X (prjMakefilesGenerator.bat and its make) not found (use -MplabX).`n$manual"
    }
    $log = Join-Path $OutDir 'build.log'
    Write-Host "release: building in $BuildDir with $MplabX, log $log"
    $oldPath = $env:PATH
    $old = $ErrorActionPreference
    $ErrorActionPreference = 'Continue'
    $code = 1
    try {
        $env:PATH = "$makeDir;$oldPath"
        Push-Location $BuildDir
        # the makefiles are not in git: the SD bootloader's first (the firmware project builds it as a subproject)
        & $generator -v (Join-Path $BuildDir 'PIC32_SD_BL.X') 2>&1 | ForEach-Object { "$_" } | Out-File -LiteralPath $log -Encoding utf8
        & $generator -v $BuildDir 2>&1 | ForEach-Object { "$_" } | Out-File -LiteralPath $log -Encoding utf8 -Append
        if (-not (Test-Path -LiteralPath (Join-Path $BuildDir 'nbproject\Makefile-default.mk'))) {
            'release: error: prjMakefilesGenerator wrote no nbproject/Makefile-default.mk' | Out-File -LiteralPath $log -Encoding utf8 -Append
        } else {
            & (Join-Path $makeDir 'make.exe') MAKE=make -f nbproject/Makefile-default.mk CONF=default build 2>&1 |
                ForEach-Object { "$_" } | Out-File -LiteralPath $log -Encoding utf8 -Append
            $code = $LASTEXITCODE
        }
    } finally {
        Pop-Location
        $env:PATH = $oldPath
        $ErrorActionPreference = $old
    }
    if ($code -ne 0) {
        Get-Content -LiteralPath $log | Select-String -Pattern 'error:|\*\*\*|Error [0-9]' | Select-Object -First 15 | ForEach-Object { Write-Host "  $($_.Line)" }
        Stop-Release "the build failed (exit $code, log $log).`n$manual"
    }
}

# 5. check and collect
if (-not (Test-Path -LiteralPath $genH)) { Stop-Release "no ${genH}: was $BuildDir built by this script?" }
$gen = [System.IO.File]::ReadAllText($genH)
if ($gen -notmatch '#define FIBERNET_FW_BUILD "release"' -or $gen -notmatch $releaseHeader) {
    Stop-Release "the version header in the build folder does not say release $version (the build changed tracked files, or was made without FIBERNET_RELEASE_BUILD=1):`n$gen"
}
$buildCommit = (Invoke-Git $BuildDir @('rev-parse', 'HEAD')).Out
if ($buildCommit -ne $commit) { Stop-Release "the build folder is commit $buildCommit, the tag is $commit." }

$hexFiles = @(Get-ChildItem -Path (Join-Path $BuildDir $BuiltDir) -Filter '*.production.hex' -File -ErrorAction SilentlyContinue |
    Where-Object { $_.Name -notlike '*.unified.hex' })
if ($hexFiles.Count -ne 1) { Stop-Release "expected one *.production.hex in $(Join-Path $BuildDir $BuiltDir), found $($hexFiles.Count)." }
$hex = $hexFiles[0].FullName
$elf = $hex.Substring(0, $hex.Length - 4) + '.elf'
if (-not (Test-Path -LiteralPath $elf)) { Stop-Release "$elf not found." }
# the image itself has to carry the release fields (the discovery reply's text is in it)
$latin1 = [System.Text.Encoding]::GetEncoding(28591)
$image = $latin1.GetString([System.IO.File]::ReadAllBytes($elf))
if ($image.IndexOf("FwVersion=$version;FwBuild=release;FwCommit=$($commit.Substring(0, 7));") -lt 0) {
    Stop-Release "the built image does not say FwVersion=$version;FwBuild=release for commit $($commit.Substring(0, 7))."
}
$problem = Test-FibernetHex $hex
if ($problem) { Stop-Release "$hex is not an image the Fibernet's SD bootloader can read: $problem." }

$asset = Join-Path $OutDir $AssetName
Copy-Item -LiteralPath $hex -Destination $asset -Force
$buildTime = ''
$timeH = Join-Path $BuildDir 'version_gen\version_time.h'
if (Test-Path -LiteralPath $timeH) {
    $t = [System.IO.File]::ReadAllText($timeH)
    if ($t -match 'FIBERNET_BUILD_DATE "([^"]*)"') { $buildTime = $Matches[1] }
    if ($t -match 'FIBERNET_BUILD_TIME "([^"]*)"') { $buildTime = "$buildTime $($Matches[1])" }
}
$manifest = [ordered]@{
    version = $version
    tag = $tag
    commit = $commit
    build_time = $buildTime
    assets = @(
        [ordered]@{
            name = $AssetName
            target = $HwTarget
            size = (Get-Item -LiteralPath $asset).Length
            sha256 = Get-Sha256 $asset
        }
    )
}
$json = $manifest | ConvertTo-Json -Depth 5
[System.IO.File]::WriteAllText((Join-Path $OutDir 'manifest.json'), $json + "`n", (New-Object System.Text.UTF8Encoding($false)))

Write-Host ''
Write-Host "release: Fibernet firmware $version ready in $OutDir"
Get-ChildItem -LiteralPath $OutDir -File | Where-Object { $_.Name -ne 'build.log' } | ForEach-Object { Write-Host "  $($_.Name)" }
Write-Host ''
Write-Host "Next (by hand): git push origin $tag, then on GitHub (TMaxElectronics/UD3-Fibernet-Firmware) create the release"
Write-Host "for $tag and attach $AssetName and manifest.json; publish it as a normal release (not a prerelease, not a draft)."
exit 0
