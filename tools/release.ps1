# Publishes a new version of DJSync: tools\release.ps1 0.2.0
# Write what changed under "## 0.2.0" in CHANGELOG.md first and commit your work. This sets the version, commits it, tags it and pushes.
# GitHub then builds and tests it and publishes the release. Every DJSync out there offers it from then on.
param(
    [Parameter(Mandatory)][string]$Version,
    [switch]$DryRun, # only check
    [switch]$Yes     # do not ask
)
$ErrorActionPreference = 'Stop'
Set-Location (Split-Path $PSScriptRoot)

function Stop-Release($why) { Write-Host "Not released. $why" -ForegroundColor Red; exit 1 }
function Invoke-Git { $out = & git @args; if ($LASTEXITCODE) { Stop-Release "git $($args[0]) failed. See the lines above." }; $out }

if ($Version -notmatch '^(0|[1-9]\d{0,3})\.(0|[1-9]\d{0,3})\.(0|[1-9]\d{0,3})$') { Stop-Release "Write the version as three numbers, for example 0.2.0." }
if ((Invoke-Git branch --show-current) -ne 'main') { Stop-Release "Switch to the main branch first." }
if (Invoke-Git status --porcelain) { Stop-Release "There are changes that are not committed. Commit them first." }
Invoke-Git fetch --quiet --tags origin main
if ([int](Invoke-Git rev-list --count HEAD..origin/main)) { Stop-Release "GitHub has commits that are not here. Run git pull first." }

$last = Invoke-Git tag --list 'v*' | Where-Object { $_ -match '^v\d+\.\d+\.\d+$' } | ForEach-Object { [version]$_.Substring(1) } | Sort-Object | Select-Object -Last 1
if ($last -and [version]$Version -le $last) { Stop-Release "The last version is $last. The new one has to be higher." }

$cmake = "$PWD\CMakeLists.txt"
$text = [IO.File]::ReadAllText($cmake)
$now = [regex]::Match($text, 'project\(DJSync VERSION (\d+\.\d+\.\d+)').Groups[1].Value
if (-not $now) { Stop-Release "CMakeLists.txt has no version in it." }
if ([version]$Version -lt [version]$now) { Stop-Release "CMakeLists.txt already says $now. The new version cannot be lower." }

# The download page says the version to search engines. What people see there comes from the published release.
$page = "$PWD\index.html"
$html = [IO.File]::ReadAllText($page)
$shown = '(?<="softwareVersion": ")\d+\.\d+\.\d+'
if ([regex]::Matches($html, $shown).Count -ne 1) { Stop-Release "index.html should have one softwareVersion." }
& "$PSScriptRoot\latest_changes.ps1" $Version -Check

$notes = & "$PSScriptRoot\release_notes.ps1" $Version
if (-not $notes) { Stop-Release "CHANGELOG.md has nothing under ""## $Version"". Write what changed there and commit it." }

Write-Host "DJSync $Version`n`n$notes`n"
if ($DryRun) { Write-Host 'Everything is ready. Nothing was changed.'; exit 0 }
if (-not $Yes -and (Read-Host 'Publish this to everyone? (y/n)') -ne 'y') { Stop-Release 'Nothing was changed.' }

[IO.File]::WriteAllText($cmake, $text.Replace("project(DJSync VERSION $now", "project(DJSync VERSION $Version"))
[IO.File]::WriteAllText($page, [regex]::Replace($html, $shown, $Version))
& "$PSScriptRoot\latest_changes.ps1" $Version
if (Invoke-Git status --porcelain) { Invoke-Git commit --quiet -m "DJSync $Version" -- CMakeLists.txt index.html }
Invoke-Git tag "v$Version"
Invoke-Git push --quiet --atomic origin main "v$Version"
Write-Host "Pushed. In about 10 minutes it is on https://github.com/frankymade/DJSync/releases, if all tests pass."
