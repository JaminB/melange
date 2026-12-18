# Phone app tests.
#   .\web\phone\test.ps1                 vectors check, relay room tests, app unit tests
#   .\web\phone\test.ps1 -E2E            ...then a full turn in headless Edge at phone size against a local relay and the
#                                        fake helper (needs `npm ci --ignore-scripts` in relay\); screenshots in test\out\shots.
#                                        Then party.mjs (the host's party screen) and links.mjs (links, the door, a guest's table)
#   .\web\phone\test.ps1 -Full           ...those two, then the turn with the real Melange.exe --phone against a fake game: a test-only
#                                        build in build\phone-e2e (needs the C++ build tools); screenshots in test\out\full.
#                                        Then invites.mjs: two such PCs and two phones (protocol section 11), and
#                                        seats-real.mjs: one PC and several phones (section 15).
#                                        That build has the direct connection (MELANGE_PHONE_DIRECT), kept to 127.0.0.1.
param([switch]$E2E, [switch]$Full, [string]$Tools = "", [int]$Port = 8799)
$ErrorActionPreference = "Stop"
$here = $PSScriptRoot
$root = Split-Path (Split-Path $here -Parent) -Parent
if (-not $Tools) { $Tools = Join-Path $root "tools" }
$node = Join-Path $Tools "node\node.exe"
$esbuild = Join-Path $Tools "esbuild\esbuild.exe"
$out = Join-Path $here "test\out"
if (Test-Path $out) { Remove-Item -Recurse -Force $out }
$fail = 0
& $node (Join-Path $root "tests\fixtures\phone\gen-vectors.mjs") --check
if ($LASTEXITCODE) { $fail++ }
& $node --test (Join-Path $root "relay\test\room.test.mjs") (Join-Path $root "relay\test\mail.test.mjs")
if ($LASTEXITCODE) { $fail++ }
$tests = @(Get-ChildItem (Join-Path $here "test\unit") -Filter *.test.ts | ForEach-Object { $_.FullName })
& $esbuild @tests --bundle --platform=node --format=esm --target=node22 --outdir="$out\unit" --out-extension:.js=.mjs --log-level=warning
if ($LASTEXITCODE) { throw "esbuild (unit tests) failed" }
$env:MELANGE_VECTORS = Join-Path $root "tests\fixtures\phone\vectors.json"
& $node --test (Get-ChildItem "$out\unit" -Filter *.mjs | ForEach-Object { $_.FullName })
if ($LASTEXITCODE) { $fail++ }
if ($E2E -or $Full) {
    $dist = Join-Path $out "app"
    & (Join-Path $here "build.ps1") -Out $dist -Relay "ws://127.0.0.1:$Port" -Tools $Tools
}
if ($E2E) {
    & $node (Join-Path $here "test\e2e.mjs") $dist $Port (Join-Path $out "shots")
    if ($LASTEXITCODE) { $fail++ }
}
if ($E2E -or $Full) {
    # The party on the host's phone, then the links, the door and the guest's side of it: each against the fake helper.
    foreach ($name in "party", "links") {
        & $node (Join-Path $here "test\$name.mjs") $dist $Port (Join-Path $out "shots\$name")
        if ($LASTEXITCODE) { $fail++ }
    }
}
if ($Full) {
    $vswhere = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
    $vs = & $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
    if (-not $vs) { throw "Visual Studio C++ build tools not found" }
    cmd /c "`"$vs\VC\Auxiliary\Build\vcvars32.bat`" >nul && set" | ForEach-Object {
        if ($_ -match '^([^=]+)=(.*)$') { Set-Item -Path "env:$($matches[1])" -Value $matches[2] }
    }
    $bin = Join-Path $root "build\phone-e2e"
    # Never the deployed addresses of config.json in a test build: if a test forgot its own, it reaches nothing.
    cmake --preset x86-release -S $root -B $bin -DMELANGE_PHONE_TEST_HOOKS=ON -DMELANGE_PHONE_DIRECT=ON `
        -DMELANGE_PHONE_APP_URL=http://127.0.0.1:9/ -DMELANGE_PHONE_RELAY_URL=ws://127.0.0.1:9
    if ($LASTEXITCODE) { throw "cmake configure failed" }
    cmake --build $bin --target melange_launcher phone_test_window
    if ($LASTEXITCODE) { throw "cmake build failed" }
    & $node (Join-Path $here "test\full-turn.mjs") $dist $Port (Join-Path $bin "Melange.exe") (Join-Path $out "full") (Join-Path $bin "phone_test_window.exe")
    if ($LASTEXITCODE) { $fail++ }
    # Two PCs and two phones: hosting a lobby and inviting a friend.
    & $node (Join-Path $here "test\invites.mjs") $dist $Port (Join-Path $bin "Melange.exe") (Join-Path $out "invites")
    if ($LASTEXITCODE) { $fail++ }
    # One PC and several phones.
    & $node (Join-Path $here "test\seats-real.mjs") $dist $Port (Join-Path $bin "Melange.exe") (Join-Path $out "seats-real")
    if ($LASTEXITCODE) { $fail++ }
}
if ($fail) { Write-Host "phone tests: FAILED"; exit 1 }
Write-Host "phone tests: passed"
