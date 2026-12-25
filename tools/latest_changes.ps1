# Writes the three newest changes into index.html: tools\latest_changes.ps1
# The page asks GitHub for them too. This is what people see when GitHub does not answer, so run it before a push. A release does it by itself.
param(
    [string]$Version, # the release that is about to be tagged, it goes on top
    [switch]$Check    # only see if it would work
)
$ErrorActionPreference = 'Stop'
$root = Split-Path $PSScriptRoot
$github = 'https://github.com/frankymade/DJSync'

$items = @()
if ($Version) { $items += , @("$github/releases/tag/v$Version", "DJSync $Version", (Get-Date)) }
[Console]::OutputEncoding = [Text.UTF8Encoding]::new($false)
$log = & git -C $root log "-$(3 - $items.Count)" --format=%h%x09%cs%x09%s
if ($LASTEXITCODE) { throw 'git log failed.' }
foreach ($line in $log) {
    $hash, $day, $name = $line -split "`t", 3
    $items += , @("$github/commit/$hash", $name, [datetime]$day)
}

$page = "$root\index.html"
$html = [IO.File]::ReadAllText($page)
$list = [regex]::Matches($html, '(?s)(?<=<h2 id="changes">Latest changes</h2>\s*<ol>\r?\n).*?(?=[ \t]*</ol>)')
if ($list.Count -ne 1) { throw 'index.html should have one list under Latest changes.' }
if ($Check) { exit 0 }

$end = if ($html.Contains("`r`n")) { "`r`n" } else { "`n" }
$en = [Globalization.CultureInfo]::InvariantCulture
$new = ($items | ForEach-Object {
    '        <li><a href="{0}"><span>{1}</span><time datetime="{2}">{3}</time></a></li>{4}' -f $_[0], [Net.WebUtility]::HtmlEncode($_[1]), $_[2].ToString('yyyy-MM-dd', $en), $_[2].ToString('MMM d, yyyy', $en), $end
}) -join ''
[IO.File]::WriteAllText($page, $html.Substring(0, $list[0].Index) + $new + $html.Substring($list[0].Index + $list[0].Length))
