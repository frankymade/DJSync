# Prints what CHANGELOG.md says about one version: tools\release_notes.ps1 0.2.0
param([Parameter(Mandatory)][string]$Version)
$text = [IO.File]::ReadAllText("$(Split-Path $PSScriptRoot)\CHANGELOG.md") -replace "`r", ''
[regex]::Match($text, "(?ms)^## $([regex]::Escape($Version))\n(.*?)(?=^## |\z)").Groups[1].Value.Trim()
