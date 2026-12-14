[CmdletBinding()]
param(
    [Parameter(Mandatory)][ValidateSet('Initialize', 'Start', 'Stop', 'Finalize')][string] $Action,
    [string] $StateFile = $(Join-Path ($env:RUNNER_TEMP ?? (Get-Location)) 'build-metrics-state.json'),
    [string] $Phase,
    [string] $JobName,
    [string] $BuildDirectory,
    [string] $OutputFile = 'build-metrics.json'
)

$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest
$Utf8 = [Text.UTF8Encoding]::new($false)
$StateFile = [IO.Path]::GetFullPath($StateFile)
$OutputFile = [IO.Path]::GetFullPath($OutputFile)

function Write-Text($Path, $Text, [switch] $Append) {
    if ($Append) { [IO.File]::AppendAllText($Path, $Text, $Utf8) }
    else { [IO.File]::WriteAllText($Path, $Text, $Utf8) }
}

function Save-State($State) {
    $parent = Split-Path -Parent $StateFile
    if ($parent) { [IO.Directory]::CreateDirectory($parent) | Out-Null }
    Write-Text $StateFile ($State | ConvertTo-Json -Depth 6)
}

function Read-State {
    if (!(Test-Path $StateFile -PathType Leaf)) { throw "Build metrics state does not exist: $StateFile" }
    Get-Content $StateFile -Raw | ConvertFrom-Json -AsHashtable
}

function Get-UnionMilliseconds($Intervals) {
    $items = @($Intervals | Sort-Object start, end)
    if (!$items.Count) { return 0L }
    $start = [long]$items[0].start
    $end = [long]$items[0].end
    $total = 0L
    foreach ($item in $items | Select-Object -Skip 1) {
        if ([long]$item.start -le $end) { $end = [Math]::Max($end, [long]$item.end) }
        else {
            $total += $end - $start
            $start = [long]$item.start
            $end = [long]$item.end
        }
    }
    $total + $end - $start
}

function Get-BuildUsage($Path, $InitializedAt) {
    if (!$Path) { return @{ path = $null; bytes = $null; dependencyBytes = $null; fetch = @() } }
    $path = [IO.Path]::GetFullPath($Path)
    if (!(Test-Path $path -PathType Container)) {
        return @{ path = $path; bytes = $null; dependencyBytes = $null; fetch = @() }
    }

    $bytes = 0L
    $dependencyBytes = 0L
    $stamps = @{}
    foreach ($file in Get-ChildItem $path -File -Recurse -Force -ErrorAction SilentlyContinue) {
        $bytes += [long]$file.Length
        if ($file.FullName -match '[\\/]_deps[\\/]') { $dependencyBytes += [long]$file.Length }
        if ($file.Name -match '^(.*-populate)-(mkdir|download)$') {
            $key = Join-Path $file.DirectoryName $Matches[1]
            if (!$stamps.Contains($key)) { $stamps[$key] = @{} }
            $stamps[$key][$Matches[2]] = [DateTimeOffset]$file.LastWriteTimeUtc
        }
    }

    $initialized = [DateTimeOffset]::Parse($InitializedAt)
    $fetch = @()
    foreach ($entry in $stamps.GetEnumerator()) {
        if ($entry.Value.Contains('mkdir') -and $entry.Value.Contains('download') -and
            $entry.Value.download -ge $initialized) {
            $fetch += @{
                kind = 'fetchcontent'
                start = $entry.Value.mkdir.ToUnixTimeMilliseconds()
                end = $entry.Value.download.ToUnixTimeMilliseconds()
            }
        }
    }
    @{ path = $path; bytes = $bytes; dependencyBytes = $dependencyBytes; fetch = $fetch }
}

function Get-CcacheStats {
    $ccache = Get-Command ccache -ErrorAction SilentlyContinue
    if (!$ccache) { return @{ tool = $null; hits = $null; misses = $null; hitRatePercent = $null; sizeBytes = $null } }
    $raw = @{}
    foreach ($line in @(& $ccache.Source --print-stats 2>$null)) {
        if ($line -match '^(\S+)\s+(-?\d+)$') { $raw[$Matches[1]] = [long]$Matches[2] }
    }
    if ($LASTEXITCODE -ne 0) { return @{ tool = 'ccache'; hits = $null; misses = $null; hitRatePercent = $null; sizeBytes = $null } }
    $hits = [long]($raw['direct_cache_hit'] ?? 0) + [long]($raw['preprocessed_cache_hit'] ?? 0)
    $misses = [long]($raw['cache_miss'] ?? 0)
    $requests = $hits + $misses
    @{
        tool = 'ccache'
        hits = $hits
        misses = $misses
        hitRatePercent = if ($requests) { [Math]::Round(100.0 * $hits / $requests, 2) } else { $null }
        sizeBytes = if ($raw.Contains('cache_size_kibibyte')) { [long]$raw['cache_size_kibibyte'] * 1024L } else { $null }
    }
}

function Format-Duration($Seconds) {
    if ($null -eq $Seconds) { 'not recorded' } else { "$([Math]::Round([double]$Seconds, 1)) s" }
}

function Format-Size($Bytes) {
    if ($null -eq $Bytes) { return 'not available' }
    $value = [double]$Bytes
    $units = @('B', 'KiB', 'MiB', 'GiB', 'TiB')
    $index = 0
    while ($value -ge 1024 -and $index -lt $units.Count - 1) { $value /= 1024; $index++ }
    "$([Math]::Round($value, 2)) $($units[$index])"
}

if ($Action -eq 'Initialize') {
    $parent = Split-Path -Parent $StateFile
    [IO.Directory]::CreateDirectory($parent) | Out-Null
    $dependencyLog = Join-Path $parent 'dependency-timings.tsv'
    Remove-Item $dependencyLog -Force -ErrorAction SilentlyContinue
    $npm = Get-Command ($IsWindows ? 'npm.cmd' : 'npm') -ErrorAction SilentlyContinue
    $npmCache = $null
    if ($npm) {
        $npmCacheOutput = & $npm.Source config get cache 2>$null | Select-Object -Last 1
        if ($npmCacheOutput) { $npmCache = $npmCacheOutput.Trim() }
    }
    Save-State @{
        jobName = $JobName
        initializedAtUtc = [DateTimeOffset]::UtcNow.ToString('o')
        dependencyLog = $dependencyLog
        npmLogs = if ($npmCache) { Join-Path $npmCache '_logs' } else { $null }
        phases = @{}
    }
    if ($env:GITHUB_ENV) {
        Write-Text $env:GITHUB_ENV "BABYLON_NATIVE_DEPENDENCY_METRICS=$dependencyLog`nnpm_config_timing=true`n" -Append
    }
    $env:BABYLON_NATIVE_DEPENDENCY_METRICS = $dependencyLog
    $env:npm_config_timing = 'true'

    $initDirectory = Join-Path $HOME '.gradle/init.d'
    [IO.Directory]::CreateDirectory($initDirectory) | Out-Null
    Write-Text (Join-Path $initDirectory 'babylon-native-build-metrics.gradle') @'
import java.util.Collections
import java.util.IdentityHashMap
import org.gradle.api.artifacts.DependencyResolutionListener
import org.gradle.api.artifacts.ResolvableDependencies
def path = System.getenv('BABYLON_NATIVE_DEPENDENCY_METRICS')
if (path) {
    def lock = new Object()
    def starts = Collections.synchronizedMap(new IdentityHashMap())
    def write = { kind, start, end ->
        synchronized (lock) { new File(path).append("${kind}\t-\t${start}\t${end}\n", 'UTF-8') }
    }
    def configureStart = System.currentTimeMillis()
    def taskStart = null
    gradle.addListener(new DependencyResolutionListener() {
        void beforeResolve(ResolvableDependencies value) { starts.put(value, System.currentTimeMillis()) }
        void afterResolve(ResolvableDependencies value) {
            def start = starts.remove(value)
            if (start != null) write('gradle', start, System.currentTimeMillis())
        }
    })
    gradle.projectsEvaluated { write('phase.configure', configureStart, System.currentTimeMillis()) }
    gradle.taskGraph.whenReady { taskStart = System.currentTimeMillis() }
    gradle.buildFinished { if (taskStart != null) write('phase.build', taskStart, System.currentTimeMillis()) }
}
'@
    return
}

$state = Read-State
$now = [DateTimeOffset]::UtcNow.ToUnixTimeMilliseconds()
if ($Action -eq 'Start') {
    if (!$Phase) { throw '-Phase is required for Start.' }
    $key = $Phase.ToLowerInvariant()
    if ($state.phases.Contains($key) -and $null -ne $state.phases[$key].active) { throw "Phase '$Phase' is already running." }
    if (!$state.phases.Contains($key)) { $state.phases[$key] = @{ milliseconds = 0L; active = $null } }
    $state.phases[$key].active = $now
    Save-State $state
    return
}

if ($Action -eq 'Stop') {
    if (!$Phase) { throw '-Phase is required for Stop.' }
    $key = $Phase.ToLowerInvariant()
    if (!$state.phases.Contains($key) -or $null -eq $state.phases[$key].active) { throw "Phase '$Phase' is not running." }
    $state.phases[$key].milliseconds = [long]$state.phases[$key].milliseconds + $now - [long]$state.phases[$key].active
    $state.phases[$key].active = $null
    Save-State $state
    return
}

foreach ($entry in @($state.phases.GetEnumerator())) {
    if ($null -ne $entry.Value.active) {
        $entry.Value.milliseconds = [long]$entry.Value.milliseconds + $now - [long]$entry.Value.active
        $entry.Value.active = $null
    }
}

$dependencyIntervals = @()
$automaticPhases = @{}
if (Test-Path $state.dependencyLog -PathType Leaf) {
    foreach ($line in Get-Content $state.dependencyLog) {
        $parts = $line -split "`t", 4
        $start = 0L
        $end = 0L
        if ($parts.Count -ne 4 -or ![long]::TryParse($parts[2], [ref]$start) -or ![long]::TryParse($parts[3], [ref]$end)) { continue }
        $interval = @{ kind = $parts[0]; start = $start; end = $end }
        if ($interval.kind.StartsWith('phase.')) {
            $name = $interval.kind.Substring(6)
            if (!$automaticPhases.Contains($name)) { $automaticPhases[$name] = @() }
            $automaticPhases[$name] += $interval
        } else { $dependencyIntervals += $interval }
    }
}

$initialized = [DateTimeOffset]::Parse($state.initializedAtUtc)
if ($state.npmLogs -and (Test-Path $state.npmLogs -PathType Container)) {
    foreach ($file in Get-ChildItem $state.npmLogs -File -Filter '*-timing.json') {
        if ([DateTimeOffset]$file.LastWriteTimeUtc -lt $initialized) { continue }
        try { $timing = Get-Content $file.FullName -Raw | ConvertFrom-Json -AsHashtable } catch { continue }
        if ($timing['metadata']['command'][0] -notin @('ci', 'install') -or !$timing['timers'].Contains('npm')) { continue }
        $end = ([DateTimeOffset]$file.LastWriteTimeUtc).ToUnixTimeMilliseconds()
        $dependencyIntervals += @{ kind = 'npm'; start = $end - [long]$timing['timers']['npm']; end = $end }
    }
}

foreach ($entry in $automaticPhases.GetEnumerator()) {
    if (!$state.phases.Contains($entry.Key)) {
        $state.phases[$entry.Key] = @{ milliseconds = Get-UnionMilliseconds $entry.Value; active = $null }
    }
}

$disk = Get-BuildUsage $BuildDirectory $state.initializedAtUtc
$dependencyIntervals += @($disk.fetch)
$phases = [ordered]@{}
foreach ($name in @('configure', 'build', 'test')) {
    $phases[$name] = if ($state.phases.Contains($name)) {
        [Math]::Round([long]$state.phases[$name].milliseconds / 1000.0, 3)
    } else { $null }
}

$dependencySeconds = [ordered]@{}
foreach ($kind in @('fetchcontent', 'npm', 'gradle')) {
    $items = @($dependencyIntervals | Where-Object kind -eq $kind)
    $dependencySeconds[$kind] = if ($items.Count) {
        [Math]::Round((Get-UnionMilliseconds $items) / 1000.0, 3)
    } elseif ($kind -eq 'fetchcontent' -and $null -ne $disk.bytes) { 0.0 }
    else { $null }
}

$cache = Get-CcacheStats
$report = [ordered]@{
    schemaVersion = 1
    generatedAtUtc = [DateTimeOffset]::UtcNow.ToString('o')
    job = @{ name = $state.jobName; workflow = $env:GITHUB_WORKFLOW; runnerOs = $env:RUNNER_OS; commit = $env:GITHUB_SHA }
    phases = $phases
    compilerCache = $cache
    dependencies = [ordered]@{
        seconds = if ($dependencyIntervals.Count) { [Math]::Round((Get-UnionMilliseconds $dependencyIntervals) / 1000.0, 3) } else { $null }
        fetchContentSeconds = $dependencySeconds.fetchcontent
        npmSeconds = $dependencySeconds.npm
        gradleSeconds = $dependencySeconds.gradle
    }
    diskUsage = [ordered]@{
        buildDirectory = $disk.path
        buildDirectoryBytes = $disk.bytes
        dependencyDirectoriesBytes = $disk.dependencyBytes
        producedBinariesBytes = $null
    }
}

$parent = Split-Path -Parent $OutputFile
if ($parent) { [IO.Directory]::CreateDirectory($parent) | Out-Null }
Write-Text $OutputFile ($report | ConvertTo-Json -Depth 6)
Save-State $state

$hitRate = if ($null -ne $cache.hitRatePercent) { "$($cache.hitRatePercent)%" } else { 'not available' }
$summary = @"
## Build metrics

| Metric | Value |
| --- | ---: |
| Configure time | $(Format-Duration $phases.configure) |
| Build time | $(Format-Duration $phases.build) |
| Test time | $(Format-Duration $phases.test) |
| Dependency time (all) | $(Format-Duration $report.dependencies.seconds) |
| FetchContent downloads | $(Format-Duration $dependencySeconds.fetchcontent) |
| npm install | $(Format-Duration $dependencySeconds.npm) |
| Gradle dependency resolution | $(Format-Duration $dependencySeconds.gradle) |
| Compiler cache hits | $($cache.hits ?? 'not available') |
| Compiler cache misses | $($cache.misses ?? 'not available') |
| Compiler cache hit rate | $hitRate |
| Compiler cache size | $(Format-Size $cache.sizeBytes) |
| Build directory | $(Format-Size $disk.bytes) |
| Build directory _deps | $(Format-Size $disk.dependencyBytes) |

FetchContent download time comes from CMake population stamps; npm and Gradle cover their dependency-resolution calls. Build-directory usage includes intermediates and is not a produced-binary size measurement.

"@
if ($env:GITHUB_STEP_SUMMARY) { Write-Text $env:GITHUB_STEP_SUMMARY $summary -Append }
else { Write-Output $summary }
