# Fetches the phone app's dependencies with scripts\web\fetch.ps1 (no npm, checked against phone.lock.json) into
# web\phone\node_modules. The same run puts the portable Node and esbuild into tools\ if they are not there yet.
$ErrorActionPreference = "Stop"
$root = Split-Path (Split-Path $PSScriptRoot -Parent) -Parent
& (Join-Path $root "scripts\web\fetch.ps1") -Lock (Join-Path $PSScriptRoot "phone.lock.json") -Dest $PSScriptRoot
