#requires -Version 5.1
[CmdletBinding()]
param([string]$RepositoryRoot = '')
$ErrorActionPreference = 'Stop'
if (-not $RepositoryRoot) { $RepositoryRoot = Join-Path $PSScriptRoot '../..' }
$files = @(& git -C $RepositoryRoot -c core.quotepath=false ls-files --cached --others --exclude-standard)
if ($LASTEXITCODE -ne 0) { throw 'Cannot enumerate project files.' }
function Test-ProjectFileName([string]$Path) {
    $name = [IO.Path]::GetFileName($Path)
    if ($Path -cin '.editorconfig','.gitattributes','.gitignore','LICENSE','appveyor.yml') { return $true }
    if ($Path -cmatch '^vSMR/data/AVISO/') {
        return $name -cmatch '^(version\.txt|[A-Z0-9]{4}(_[A-Z][a-z0-9]*)?\.geojson)$'
    }
    if ($Path -cmatch '^vSMR/data/aircraft_icons/') { return $name -cmatch '^[a-z0-9]+\.png$' }
    if ($Path -cmatch '/results/' -and $name -cmatch '^20\d\d-\d\d-\d\d\.(md|csv)$') { return $true }
    if ($name -cin 'README.md','CHANGELOG.md') { return $true }
    switch -Regex ($name) {
        '\.(cpp|hpp|h|cs|rc|rc2|hlsl|props)$' {
            return $name -cmatch '^[A-Z][A-Za-z0-9]*(\.[A-Z][A-Za-z0-9]*)*\.[a-z0-9]+$'
        }
        '\.(sln|vcxproj|filters|def)$' {
            return $name -cmatch '^vSMR(\.?[A-Z][A-Za-z0-9]*)?\.(sln|vcxproj(\.filters)?|def)$'
        }
        '\.(js|css|html)$' { return $name -cmatch '^[a-z][a-z0-9]*(-[a-z0-9]+)*\.[a-z]+$' }
        '\.png$' { return $name -cmatch '^([A-Z0-9]{4}_)?[a-z][a-z0-9]*(_[a-z0-9]+)*\.png$' }
        default { return $name -cmatch '^[a-z][a-z0-9]*(_[a-z0-9]+)*\.[a-z0-9]+$' }
    }
}

$owned = @($files | Where-Object { $_ -cnotmatch '^(lib/|smart-ground/|vSMR/data/Licenses/)' })
$invalid = @($owned | Where-Object { -not (Test-ProjectFileName $_) })
if ($invalid.Count) { throw "See README.md, File naming. Invalid paths: $($invalid -join ', ')" }
foreach ($bad in 'File Name.txt','myClass.cpp','task_runner.js','test-file.ps1','new_file.JSON',
    'vSMR/data/AVISO/lfpg.geojson','vSMR/data/aircraft_icons/A320.png','misc file.xyz') {
    if (Test-ProjectFileName $bad) { throw "Invalid filename accepted: $bad" }
}
Write-Host "File naming verified: $($owned.Count) project-owned files."
