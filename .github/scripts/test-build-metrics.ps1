[CmdletBinding()]
param(
    [string] $Reporter = $(Join-Path $PSScriptRoot 'build-metrics.ps1')
)

$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest

$RepoRoot = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot '..\..'))
$TestRoot = Join-Path $RepoRoot "build\build-metrics-script-test-$PID"
$OriginalSummary = $env:GITHUB_STEP_SUMMARY

function Assert-Equal($Expected, $Actual, $Message) {
    if ($Expected -ne $Actual) { throw "$Message Expected '$Expected', got '$Actual'." }
}

function Assert-True($Condition, $Message) {
    if (!$Condition) { throw $Message }
}

function New-TestState($Path) {
    $state = @{
        jobName = 'build-metrics-test'
        initializedAtUtc = [DateTimeOffset]::UtcNow.ToString('o')
        dependencyLog = Join-Path $TestRoot 'missing-dependencies.tsv'
        npmLogs = $null
        cacheStatsResetAtUtc = $null
        phases = @{}
    }
    [IO.File]::WriteAllText($Path, ($state | ConvertTo-Json -Depth 6), [Text.UTF8Encoding]::new($false))
}

function global:cmake {
    [IO.File]::AppendAllText($env:BUILD_METRICS_TEST_CMAKE_LOG, (($args -join "`t") + "`n"))
    $phase = if ($args.Count -and $args[0] -eq '--build') { 'build' } else { 'configure' }
    $global:LASTEXITCODE = if ($env:BUILD_METRICS_TEST_FAIL -eq $phase) { 42 } else { 0 }
}

try {
    Remove-Item $TestRoot -Recurse -Force -ErrorAction SilentlyContinue
    $build = Join-Path $TestRoot 'build'
    $androidApp = Join-Path $TestRoot 'android-app'
    $androidLibrary = Join-Path $TestRoot 'android-library'
    [IO.Directory]::CreateDirectory($build) | Out-Null
    [IO.Directory]::CreateDirectory($androidApp) | Out-Null
    [IO.Directory]::CreateDirectory($androidLibrary) | Out-Null
    [IO.File]::WriteAllBytes((Join-Path $build 'staging.lib'), [byte[]](1..7))
    [IO.File]::WriteAllBytes((Join-Path $androidApp 'app.apk'), [byte[]](1..3))
    [IO.File]::WriteAllBytes((Join-Path $androidApp 'addon.node'), [byte[]](1..4))
    [IO.File]::WriteAllBytes((Join-Path $androidLibrary 'libBabylonNativeEmbedding.so'), [byte[]](1..5))

    $env:BUILD_METRICS_TEST_CMAKE_LOG = Join-Path $TestRoot 'cmake.log'
    $env:BUILD_METRICS_TEST_FAIL = ''
    $state = Join-Path $TestRoot 'success-state.json'
    $output = Join-Path $TestRoot 'success-report.json'
    New-TestState $state
    & $Reporter MeasureIncremental -StateFile $state -OutputFile $output -BuildDirectory $build -BuildTargets all
    & $Reporter Finalize -StateFile $state -OutputFile $output -BuildDirectory $build -ArtifactDirectories @($androidApp, $androidLibrary) | Out-Null
    $report = Get-Content $output -Raw | ConvertFrom-Json
    Assert-Equal 'succeeded' $report.phaseStatus.incrementalconfigure 'Configure status was not recorded.'
    Assert-Equal 'succeeded' $report.phaseStatus.incrementalbuild 'Build status was not recorded.'
    Assert-True ($null -ne $report.phases.incrementalconfigure) 'Successful configure duration was omitted.'
    Assert-True ($null -ne $report.phases.incrementalbuild) 'Successful build duration was omitted.'
    Assert-Equal 3 $report.diskUsage.producedArtifactCount 'Artifact inventory did not use the requested output roots.'
    Assert-Equal 12 $report.diskUsage.producedArtifactBytes 'Artifact inventory size was incorrect.'
    Assert-True ((Get-Content $env:BUILD_METRICS_TEST_CMAKE_LOG -Raw) -match "--target`tall") 'The requested build target was not forwarded.'

    $env:BUILD_METRICS_TEST_FAIL = 'configure'
    $env:GITHUB_STEP_SUMMARY = Join-Path $TestRoot 'configure-failure-summary.md'
    $state = Join-Path $TestRoot 'configure-failure-state.json'
    $output = Join-Path $TestRoot 'configure-failure-report.json'
    New-TestState $state
    $failed = $false
    try { & $Reporter MeasureIncremental -StateFile $state -OutputFile $output -BuildDirectory $build } catch { $failed = $true }
    Assert-True $failed 'A failed incremental configure did not fail the measurement action.'
    & $Reporter Finalize -StateFile $state -OutputFile $output -BuildDirectory $build | Out-Null
    $report = Get-Content $output -Raw | ConvertFrom-Json
    Assert-Equal 'failed' $report.phaseStatus.incrementalconfigure 'Failed configure status was not recorded.'
    Assert-True ($null -eq $report.phases.incrementalconfigure) 'Failed configure published a duration.'
    Assert-True ($null -eq $report.phaseStatus.incrementalbuild) 'Build ran after configure failed.'
    Assert-True ((Get-Content $env:GITHUB_STEP_SUMMARY -Raw) -match 'failed \(duration omitted\)') 'The summary did not identify the failed phase.'

    $env:BUILD_METRICS_TEST_FAIL = 'build'
    $env:GITHUB_STEP_SUMMARY = Join-Path $TestRoot 'build-failure-summary.md'
    $state = Join-Path $TestRoot 'build-failure-state.json'
    $output = Join-Path $TestRoot 'build-failure-report.json'
    New-TestState $state
    $failed = $false
    try { & $Reporter MeasureIncremental -StateFile $state -OutputFile $output -BuildDirectory $build } catch { $failed = $true }
    Assert-True $failed 'A failed incremental build did not fail the measurement action.'
    & $Reporter Finalize -StateFile $state -OutputFile $output -BuildDirectory $build | Out-Null
    $report = Get-Content $output -Raw | ConvertFrom-Json
    Assert-Equal 'succeeded' $report.phaseStatus.incrementalconfigure 'Successful configure status was lost.'
    Assert-Equal 'failed' $report.phaseStatus.incrementalbuild 'Failed build status was not recorded.'
    Assert-True ($null -eq $report.phases.incrementalbuild) 'Failed build published a duration.'

    Write-Output 'Build metrics script tests passed.'
} finally {
    $env:GITHUB_STEP_SUMMARY = $OriginalSummary
    Remove-Item Env:\BUILD_METRICS_TEST_CMAKE_LOG -ErrorAction SilentlyContinue
    Remove-Item Env:\BUILD_METRICS_TEST_FAIL -ErrorAction SilentlyContinue
    Remove-Item Function:\cmake -ErrorAction SilentlyContinue
    Remove-Item $TestRoot -Recurse -Force -ErrorAction SilentlyContinue
}
