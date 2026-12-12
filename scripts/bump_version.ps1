param(
    [ValidateSet("patch", "minor", "major")]
    [string]$Part = "patch"
)

$versionFile = Join-Path $PSScriptRoot "..\VERSION"
$raw = (Get-Content $versionFile -Raw).Trim()
if ($raw -notmatch '^(\d+)\.(\d+)\.(\d+)$') {
    throw "Invalid SemVer in VERSION: $raw"
}

[int]$major = $Matches[1]
[int]$minor = $Matches[2]
[int]$patch = $Matches[3]

switch ($Part) {
    "major" { $major++; $minor = 0; $patch = 0 }
    "minor" { $minor++; $patch = 0 }
    "patch" { $patch++ }
}

$next = "$major.$minor.$patch"
[System.IO.File]::WriteAllText($versionFile, "$next`n", (New-Object System.Text.UTF8Encoding($false)))
Write-Output "Bumped MSI App Mirror version: $raw -> $next"
