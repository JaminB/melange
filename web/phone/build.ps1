# Builds the phone app into <Out> the way scripts\web\build.ps1 builds Oasis: tsc --noEmit, then esbuild. The relay
# address is a build-time constant from config.json; -Relay overrides it for a local test relay. -Tools names another
# folder holding node\ and esbuild\ (default: the repository's tools\).
# Usage: .\web\phone\build.ps1 [-Out <dir>] [-Relay ws://127.0.0.1:8787] [-Tools <dir>] [-SkipTypeCheck]
param([string]$Out = "", [string]$Relay = "", [string]$Tools = "", [switch]$SkipTypeCheck)
$ErrorActionPreference = "Stop"
$here = $PSScriptRoot
$root = Split-Path (Split-Path $here -Parent) -Parent
if (-not $Out) { $Out = Join-Path $here "dist" }
if (-not $Tools) { $Tools = Join-Path $root "tools" }
$Out = $ExecutionContext.SessionState.Path.GetUnresolvedProviderPathFromPSPath($Out).TrimEnd('\', '/')
# <Out> is deleted first: never the sources or a folder holding them. Inside the app's folder only the two generated
# ones may be used: dist\ and the tests' test\out\.
if (("$here\").StartsWith("$Out\", [StringComparison]::OrdinalIgnoreCase)) { throw "-Out '$Out' holds the app's sources; pick an empty folder" }
$inside = ("$Out\").StartsWith("$here\", [StringComparison]::OrdinalIgnoreCase)
$generated = @("$here\dist\", "$here\test\out\") | Where-Object { ("$Out\").StartsWith($_, [StringComparison]::OrdinalIgnoreCase) }
if ($inside -and -not $generated) { throw "-Out '$Out' is inside the app's sources; use $here\dist or a folder outside it" }
$node = Join-Path $Tools "node\node.exe"
$esbuild = Join-Path $Tools "esbuild\esbuild.exe"
foreach ($f in @($node, $esbuild, (Join-Path $here "node_modules\preact\package.json"))) {
    if (-not (Test-Path $f)) { throw "missing $f; run web\phone\fetch.ps1 first" }
}
$config = Get-Content (Join-Path $here "config.json") -Raw | ConvertFrom-Json
if (-not $Relay) { $Relay = $config.relayUrl }
if ($Relay -like "*.invalid*") { throw "set your own addresses in web\phone\config.json first (docs\phone-deploy.md)" }
if ($Relay -notmatch '^(wss://[^/\s]+|ws://(127\.0\.0\.1|localhost)(:\d+)?)$') { throw "bad relay address '$Relay' (wss://host, or ws:// on this PC)" }

# The direct connection's STUN server (protocol section 8); none for a test relay, so a test stays on this PC.
$stun = if ($Relay -like "wss://*") { "stun:stun.cloudflare.com:3478" } else { "" }

# Build id: the relay address and every input (relative path + content), in a fixed order.
$inputs = @("phone.lock.json", "tsconfig.json", "build.ps1") +
    @(Get-ChildItem (Join-Path $here "src"), (Join-Path $here "public") -Recurse -File | ForEach-Object { $_.FullName.Substring($here.Length + 1) })
$sha = [Security.Cryptography.SHA256]::Create()
$ms = New-Object IO.MemoryStream
$relayBytes = [Text.Encoding]::UTF8.GetBytes("$Relay`n")
$ms.Write($relayBytes, 0, $relayBytes.Length)
foreach ($rel in ($inputs | Sort-Object { $_ -replace '\\', '/' } -CaseSensitive)) {
    $name = [Text.Encoding]::UTF8.GetBytes(($rel -replace '\\', '/') + "`n")
    $ms.Write($name, 0, $name.Length)
    $bytes = [IO.File]::ReadAllBytes((Join-Path $here $rel))
    if ($rel -notmatch '\.(png|ttf)$') { $bytes = [Text.Encoding]::UTF8.GetBytes([Text.Encoding]::UTF8.GetString($bytes).Replace("`r`n", "`n")) }
    $ms.Write($bytes, 0, $bytes.Length)
}
$build = (($sha.ComputeHash($ms.ToArray()) | ForEach-Object { $_.ToString("x2") }) -join "").Substring(0, 12)

if (-not $SkipTypeCheck) {
    & $node (Join-Path $here "node_modules\typescript\bin\tsc") --noEmit -p (Join-Path $here "tsconfig.json")
    if ($LASTEXITCODE) { throw "tsc failed" }
}

if (Test-Path $Out) { Remove-Item -Recurse -Force $Out }
New-Item -ItemType Directory -Force $Out | Out-Null
Push-Location $here
try {
    & $esbuild "src/main.tsx" --bundle --splitting --format=esm --minify --target=chrome110,firefox115,safari16 `
        --jsx=automatic --jsx-import-source=preact --charset=utf8 --legal-comments=none `
        "--define:__BUILD__=\`"$build\`"" "--define:__RELAY_URL__=\`"$Relay\`"" "--define:__STUN__=\`"$stun\`"" `
        --entry-names="[name]" --chunk-names="chunks/[name]-[hash]" --outdir="$Out\app" --log-level=warning
    if ($LASTEXITCODE) { throw "esbuild failed" }
    # The service worker's half of invites (protocol section 11), a plain script that sw.js imports.
    & $esbuild "src/sw-invite.ts" --bundle --format=iife --minify --target=chrome110,firefox115,safari16 --charset=utf8 `
        --legal-comments=none --outfile="$Out\invite-sw.js" --log-level=warning
    if ($LASTEXITCODE) { throw "esbuild (service worker) failed" }
} finally { Pop-Location }
Copy-Item (Join-Path $here "public\*") $Out -Recurse -Force
$lic = Join-Path $here "node_modules\.licenses.txt"
if (Test-Path $lic) { Copy-Item $lic (Join-Path $Out "app\licenses.txt") }

# The content security policy may only reach the relay; the service worker gets the list of files to keep.
$utf8 = New-Object Text.UTF8Encoding($false)
$index = Join-Path $Out "index.html"
[IO.File]::WriteAllText($index, [IO.File]::ReadAllText($index).Replace("__RELAY_ORIGIN__", $Relay).Replace("__RELAY_HTTP__", ($Relay -replace '^ws', 'http')), $utf8)
$files = @("./") + @(Get-ChildItem $Out -Recurse -File | Where-Object { $_.Name -ne "sw.js" } |
    ForEach-Object { "./" + ($_.FullName.Substring($Out.Length + 1) -replace '\\', '/') })
$sw = Join-Path $Out "sw.js"
$list = ($files | ForEach-Object { "`"$_`"" }) -join ","
[IO.File]::WriteAllText($sw, [IO.File]::ReadAllText($sw).Replace("__BUILD__", $build).Replace('"__FILES__"', $list), $utf8)
[IO.File]::WriteAllText((Join-Path $Out "build.txt"), "$build`n", $utf8)
$js = (Get-ChildItem (Join-Path $Out "app") -Recurse -File -Filter *.js | Measure-Object Length -Sum).Sum
Write-Host "phone: build $build, relay $Relay, $([math]::Round($js / 1024, 1)) KB of JavaScript -> $Out"
