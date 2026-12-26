#requires -Version 5.1
[CmdletBinding()]
param(
    [Parameter(Mandatory)][string]$ReplayDirectory,
    [string]$PythonPath = 'python',
    [string]$RepositoryRoot = ''
)

$ErrorActionPreference = 'Stop'
if (-not $RepositoryRoot) { $RepositoryRoot = Join-Path $PSScriptRoot '..\..' }
$RepositoryRoot = (Resolve-Path -LiteralPath $RepositoryRoot).ProviderPath
$project = Join-Path $RepositoryRoot 'smart-ground'
$native = Join-Path $RepositoryRoot 'vSMR\tests\bin\Release\vSMR.Tests.exe'
$tsx = Join-Path $project 'node_modules\tsx\dist\cli.mjs'
if (-not (Test-Path -LiteralPath $ReplayDirectory -PathType Container)) { throw 'LFPG replay directory not found.' }
if (-not (Test-Path -LiteralPath $native -PathType Leaf)) { throw 'Build vSMR.Tests in Release mode first.' }
if (-not (Test-Path -LiteralPath $tsx -PathType Leaf)) { throw 'Install smart-ground dependencies with npm ci first.' }
$ReplayDirectory = (Resolve-Path -LiteralPath $ReplayDirectory).ProviderPath
$python = (Get-Command -Name $PythonPath -CommandType Application | Select-Object -First 1).Source
$node = (Get-Command -Name node -CommandType Application | Select-Object -First 1).Source

function Invoke-ReplayStage([string]$Stage, [string]$Program, [string[]]$Arguments) {
    Write-Host "Smart Ground - $Stage"
    # Neither source paths nor lines from a malformed replay belong in a CI log.
    try {
        # Windows PowerShell can turn a harmless native stderr warning into
        # a terminating error. Check the process exit code instead.
        $ErrorActionPreference = 'Continue'
        $messages = @(& $Program @Arguments 2>&1)
        $status = $LASTEXITCODE
    } catch {
        throw "Smart Ground failed during $Stage. Child output suppressed for privacy."
    } finally {
        $ErrorActionPreference = 'Stop'
    }
    if ($status -ne 0) {
        $detail = switch -Regex ($messages -join "\n") {
            'complete set of six LFPG' { 'Check the six required LFPG recordings.'; break }
            'changed during scan' { 'A recording changed during import.'; break }
            'exercise substantial observed traffic|expected local corpus' { 'Insufficient replay coverage.'; break }
            'cannot find module|module_not_found' { 'Missing TypeScript validation dependency.'; break }
            'does not match the LFPG manifests|invalid Smart Ground dataSha256' { 'Inconsistent LFPG dataset.'; break }
            default { 'Child output suppressed for privacy.' }
        }
        throw "Smart Ground failed during $Stage (exit $status). $detail"
    }
}

# Keep both validators' expected directory structures outside the checkout.
# The Python parser streams only the six named recordings, in read-only mode.
$tempBase = [IO.Path]::GetFullPath([IO.Path]::GetTempPath())
$name = 'vsmr-lfpg-replays-' + [Guid]::NewGuid().ToString('N')
$sandbox = Join-Path $tempBase $name
$created = New-Item -ItemType Directory -Path $sandbox
try {
    $reference = Join-Path $sandbox 'smart-ground'
    $scripts = Join-Path $reference 'scripts'
    $cache = Join-Path $reference 'tmp\replay-cache'
    $graph = Join-Path $sandbox 'vSMR\data\SmartGround'
    foreach ($subdir in 'docs', 'smart-ground\docs', 'smart-ground\scripts', 'smart-ground\public\data',
            'smart-ground\src\core', 'vSMR\data\SmartGround') {
        [void][IO.Directory]::CreateDirectory((Join-Path $sandbox $subdir))
    }
    foreach ($file in 'package.json', 'tsconfig.json', 'scripts\import_euroscope_replays.py', 'scripts\replay_format.py',
            'scripts\validate-replays.ts', 'public\data\lfpg.json', 'public\data\lfpg-operations.json',
            'public\data\lfpg-aircraft-restrictions.json', 'public\data\lfpg-corridors.json') {
        Copy-Item -LiteralPath (Join-Path $project $file) -Destination (Join-Path $reference $file)
    }
    Get-ChildItem -LiteralPath (Join-Path $project 'src\core') -File -Filter '*.ts' |
        Copy-Item -Destination (Join-Path $reference 'src\core')
    # Use the actual packaged graph and matching sidecars for the native test.
    foreach ($file in 'lfpg.json', 'lfpg_operations.json', 'lfpg_aircraft_restrictions.json', 'lfpg_corridors.json') {
        Copy-Item -LiteralPath (Join-Path $RepositoryRoot "vSMR\data\SmartGround\$file") -Destination $graph
    }
    Copy-Item -LiteralPath (Join-Path $RepositoryRoot 'vSMR\data\aircraft_types.json') -Destination (Join-Path $sandbox 'vSMR\data')

    Invoke-ReplayStage 'importing six LFPG sessions' $python @(
        '-B', '-E', '-s', (Join-Path $scripts 'import_euroscope_replays.py'),
        '--validation-only', '--source', $ReplayDirectory, '--output', $cache
    )
    Invoke-ReplayStage 'generating provisional route references' $node @(
        $tsx, '--no-cache', (Join-Path $scripts 'validate-replays.ts')
    )
    Invoke-ReplayStage 'checking native predictions' $native @('--smart-ground-replays', $sandbox)
    Invoke-ReplayStage 'checking gate, post-push and arrival tracks offline' $native @('--smart-ground-offline-replay', $sandbox)
    $summary = Get-Content -LiteralPath (Join-Path $sandbox 'docs\smart_ground_native_validation.json') -Raw | ConvertFrom-Json
    if ($summary.sessions -ne 6) { throw 'The native validation did not replay all six sessions.' }
    Write-Host ("Smart Ground replay checks passed - {0} sessions, {1} provisional tracks, {2} reports, {3} accepted, {4} prediction cycles in {5} ms." -f
        $summary.sessions, $summary.tracksWithProvisionalReferences, $summary.recordedReports,
        $summary.acceptedReports, $summary.predictionCycles, $summary.elapsedMilliseconds)
    Write-Host 'Replay checks cover tracking invariants. Taxi clearances and collision ground truth are unavailable.'
} finally {
    $actual = (Get-Item -LiteralPath $created.FullName -Force).FullName
    if ($actual -ne [IO.Path]::GetFullPath((Join-Path $tempBase $name))) { throw 'Unexpected replay workspace path.' }
    Remove-Item -LiteralPath $actual -Recurse -Force
}
