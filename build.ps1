# Tests and builds the mods into release\. Nothing else is needed to publish a version: raise it in Cargo.toml first.
$ErrorActionPreference = 'Stop'
Set-Location $PSScriptRoot
function Invoke-Step([scriptblock]$step) { & $step; if ($LASTEXITCODE) { throw "failed: $step" } }

# The files say nothing about the computer they were built on.
$cargo = if ($env:CARGO_HOME) { $env:CARGO_HOME } else { "$HOME\.cargo" }
$env:CARGO_ENCODED_RUSTFLAGS = @("--remap-path-prefix=$cargo=cargo", "--remap-path-prefix=$PSScriptRoot=.") -join [char]0x1f

Invoke-Step { cargo test --release --locked }
Invoke-Step { cargo build --release --locked }
Invoke-Step { cmake -S . -B build -A x64 }
Invoke-Step { cmake --build build --config Release --parallel }
foreach ($t in 'tests', 'pads', 'gps-test') { Invoke-Step { & "build\Release\$t.exe" } }

New-Item -ItemType Directory -Force release | Out-Null
Copy-Item target\release\dualsense_speaker.dll release\dualsense-speaker.dll
Copy-Item target\release\dualsense_map.dll release\dualsense-map.dll
Copy-Item build\Release\dualsense-gps.asi, build\Release\gyro-aim.asi release
$parts = foreach ($f in 'vise\LICENSE', 'motion\GamepadMotion-LICENSE', 'minhook\LICENSE.txt') { "==== $f ====`r`n" + (Get-Content "third_party\$f" -Raw) }
[IO.File]::WriteAllText("$PSScriptRoot\release\THIRD-PARTY.txt", ($parts -join "`r`n"))

$version = [regex]::Match((Get-Content Cargo.toml -Raw), '(?m)^version = "([\d.]+)"').Groups[1].Value
foreach ($f in Get-ChildItem release\*.dll, release\*.asi) {
    $text = [Text.Encoding]::ASCII.GetString([IO.File]::ReadAllBytes($f.FullName))
    if (-not $text.Contains($version)) { throw "$($f.Name) does not say $version" }
    if ($text -match '[A-Z]:\\Users\\') { throw "$($f.Name) contains a path from this PC" }
}
Get-ChildItem release | Get-FileHash | Format-Table Hash, @{ n = 'File'; e = { Split-Path $_.Path -Leaf } } -AutoSize
