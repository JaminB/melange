# Assembles a DEVELOPER media pack from local files and compiles it into this build, for private and dev builds that
# test Holo before the user publishes media-v1 (design section 7, R1). Writes build\<Config>\generated\
# media_dev_manifest.h, which src\media\pack_manifest.h prefers while it exists; CI's clean builds never have one.
# Rebuild (build.ps1) afterwards. -Remove deletes the header (rebuild again to go back to the compiled manifest).
# Usage: .\scripts\make-dev-pack.ps1 -Helper <holo-media.exe> -Libmpv <libmpv-2.dll> -Deno <deno.exe> [-YtDlp <yt-dlp.exe>]
#        [-Out <folder>] [-Config x86-release]
#        .\scripts\make-dev-pack.ps1 -Remove [-Config x86-release]
#   -ReuseFrom <version> [-Reuse libmpv-2.dll,deno.exe]: a dev UPGRADE pack (the media-v2 flow). Also writes the zip of
#       the files that are not reused (melange-media-<version>-helper.zip) and media_dev_upgrade.h, so the build installs
#       by copying those files from the installed pack <version> (they must be byte-identical: pass that pack's own
#       libmpv-2.dll and deno.exe) and downloading only the small zip.
param([string]$Helper = "", [string]$Libmpv = "", [string]$Deno = "", [string]$YtDlp = "", [string]$Out = "",
      [string]$Config = "x86-release", [switch]$Remove, [string]$ReuseFrom = "", [string]$Reuse = "libmpv-2.dll,deno.exe")
$ErrorActionPreference = "Stop"
$root = Split-Path $PSScriptRoot -Parent
$gen = Join-Path $root "build\$Config\generated"
$header = Join-Path $gen "media_dev_manifest.h"
$upgradeHeader = Join-Path $gen "media_dev_upgrade.h"
if ($Remove) {
    Remove-Item $header -ErrorAction SilentlyContinue
    Remove-Item $upgradeHeader -ErrorAction SilentlyContinue
    (Get-Item (Join-Path $root "src\media\pack_manifest.h")).LastWriteTime = Get-Date
    Write-Host "Removed $header; rebuild to use the compiled pack manifest again."
    exit 0
}
foreach ($f in @($Helper, $Libmpv, $Deno)) {
    if (-not $f -or -not (Test-Path $f -PathType Leaf)) { throw "pass -Helper, -Libmpv and -Deno (existing files)" }
}
if ($YtDlp -and -not (Test-Path $YtDlp -PathType Leaf)) { throw "-YtDlp $YtDlp not found" }
if (-not (Test-Path $gen)) { throw "build\$Config does not exist yet: run build.ps1 once first" }
$py = Get-Command py -ErrorAction SilentlyContinue
$pyArgs = @("-3")
if (-not $py) { $py = Get-Command python -ErrorAction Stop; $pyArgs = @() }

if (-not $Out) { $Out = Join-Path $root "build\dev-media-pack" }
New-Item -ItemType Directory -Force $Out | Out-Null
$Out = (Resolve-Path $Out).Path
$stamp = [DateTimeOffset]::UtcNow
$version = "dev-$($stamp.ToUnixTimeSeconds())"
$stage = Join-Path $Out "stage-$version"
New-Item -ItemType Directory -Force "$stage\LICENSES" | Out-Null
Copy-Item $Helper "$stage\holo-media.exe"
Copy-Item $Libmpv "$stage\libmpv-2.dll"
Copy-Item $Deno "$stage\deno.exe"
$utf8 = New-Object Text.UTF8Encoding $false
[IO.File]::WriteAllText("$stage\LICENSES\README-dev.txt", "A developer media pack assembled by scripts/make-dev-pack.ps1. Not for distribution.`n", $utf8)
[IO.File]::WriteAllText("$stage\SOURCES.md", "# Sources`n`nDeveloper pack $version; see the published media pack for the real list.`n", $utf8)
$zip = Join-Path $Out "melange-media-$version.zip"
$zipUrl = ([Uri]$zip).AbsoluteUri

$laneUrl = "https://github.com/JaminB/melange/releases/download/media-ytdlp/media-ytdlp.json"
if ($YtDlp) {
    # A dev lane beside the pack: file:/// manifest naming a file:/// exe; the serial is the time, so it only goes up.
    $laneVer = $stamp.ToString("yyyy.MM.dd.HHmm")
    $exe = Join-Path $Out "yt-dlp-$laneVer.exe"
    Copy-Item $YtDlp $exe -Force
    $item = Get-Item $exe
    $hash = (Get-FileHash $exe -Algorithm SHA256).Hash.ToLowerInvariant()
    $json = "{`"format`":`"melange-media-ytdlp-1`",`"version`":`"$laneVer`",`"url`":`"$(([Uri]$exe).AbsoluteUri)`"," +
            "`"size`":$($item.Length),`"sha256`":`"$hash`",`"serial`":$($stamp.ToUnixTimeSeconds())}"
    $laneJson = Join-Path $Out "media-ytdlp.json"
    [IO.File]::WriteAllText($laneJson, $json + "`n", $utf8)
    $laneUrl = ([Uri]$laneJson).AbsoluteUri
}

# An array of strings is fine for a native command (only a script's named parameters are positional under 5.1).
$genArgs = @("--dev", "--assemble", $stage, "--version", $version, "--zip", $zip, "--url", $zipUrl, "--lane-url", $laneUrl, "--out", $header)
Remove-Item $upgradeHeader -ErrorAction SilentlyContinue  # a stale recipe would name another pack's helper zip
if ($ReuseFrom) {
    $helperZip = Join-Path $Out "melange-media-$version-helper.zip"
    $genArgs += @("--helper-zip", $helperZip, "--helper-url", ([Uri]$helperZip).AbsoluteUri, "--reuse-from", $ReuseFrom, "--reuse", $Reuse, "--upgrade-out", $upgradeHeader)
}
& $py.Source @pyArgs (Join-Path $PSScriptRoot "gen-media-manifest.py") @genArgs
if ($LASTEXITCODE) { exit $LASTEXITCODE }
# Ninja records only headers that were found, so a build made without the dev header does not know pack.cpp depends
# on it: touch the header that includes it, or the rebuild keeps the old (placeholder or previous dev) manifest.
(Get-Item (Join-Path $root "src\media\pack_manifest.h")).LastWriteTime = Get-Date
Remove-Item $stage -Recurse -Force
Write-Host "Dev pack $version -> $zip"
if ($ReuseFrom) { Write-Host "Upgrade: reuses $Reuse from the installed pack $ReuseFrom; helper zip $helperZip" }
Write-Host "Rebuild (build.ps1 -Config $Config) to compile it in; .\scripts\make-dev-pack.ps1 -Remove to drop it."
