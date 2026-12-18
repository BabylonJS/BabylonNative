[CmdletBinding()]
param(
    [Parameter(Mandatory)][ValidateSet('Initialize', 'ResetCache', 'Start', 'Stop', 'MeasureIncremental', 'Finalize')][string] $Action,
    [string] $StateFile = $(Join-Path ($env:RUNNER_TEMP ?? (Get-Location)) 'build-metrics-state.json'),
    [string] $Phase,
    [string] $JobName,
    [string] $BuildDirectory,
    [string] $BuildConfiguration,
    [string[]] $BuildTargets,
    [string[]] $ArtifactDirectories,
    [string] $OutputFile = 'build-metrics.json',
    [ValidateSet('Default', 'Android')][string] $PhaseProfile = 'Default'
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

function Test-ProducedArtifact($File) {
    $isProducedPath = $File.FullName -notmatch '[\\/](NuGet|node_modules|CMakeFiles)[\\/]' -and
        $File.FullName -notmatch '[\\/]_deps[\\/][^\\/]+-(src|subbuild)[\\/]'
    if (!$isProducedPath) { return $false }
    if ($File.Extension.ToLowerInvariant() -in @('.exe', '.dll', '.lib', '.a', '.dylib', '.wasm', '.apk', '.aar', '.node') -or
        $File.Name -match '\.so(\.\d+)*$') {
        return $true
    }
    if ($File.Extension -or $File.Length -lt 18) { return $false }
    try {
        $stream = $File.OpenRead()
        try {
            $header = [byte[]]::new(18)
            if ($stream.Read($header, 0, $header.Length) -ne $header.Length -or
                $header[0] -ne 0x7f -or $header[1] -ne 0x45 -or $header[2] -ne 0x4c -or $header[3] -ne 0x46) {
                return $false
            }
            $type = if ($header[5] -eq 2) { 256 * $header[16] + $header[17] } else { $header[16] + 256 * $header[17] }
            return $type -in @(2, 3)
        } finally { $stream.Dispose() }
    } catch { return $false }
}

function Get-ArtifactUsage($Paths) {
    $existingPaths = @()
    $seen = [Collections.Generic.HashSet[string]]::new([StringComparer]::OrdinalIgnoreCase)
    $bytes = 0L
    $count = 0L
    foreach ($item in @($Paths)) {
        if (!$item) { continue }
        $path = [IO.Path]::GetFullPath($item)
        if (!(Test-Path $path -PathType Container)) { continue }
        $existingPaths += $path
        foreach ($file in Get-ChildItem $path -File -Recurse -Force -ErrorAction SilentlyContinue) {
            if ($seen.Add($file.FullName) -and (Test-ProducedArtifact $file)) {
                $bytes += [long]$file.Length
                $count++
            }
        }
    }
    if (!$existingPaths.Count) { return @{ paths = @(); bytes = $null; count = $null } }
    @{ paths = $existingPaths; bytes = $bytes; count = $count }
}

function Get-BuildUsage($Path, $InitializedAt, $CollectArtifacts) {
    if (!$Path) {
        return @{ path = $null; bytes = $null; dependencyBytes = $null; artifacts = @{ paths = @(); bytes = $null; count = $null }; fetch = @() }
    }
    $path = [IO.Path]::GetFullPath($Path)
    if (!(Test-Path $path -PathType Container)) {
        return @{ path = $path; bytes = $null; dependencyBytes = $null; artifacts = @{ paths = @(); bytes = $null; count = $null }; fetch = @() }
    }

    $bytes = 0L
    $dependencyBytes = 0L
    $artifactBytes = 0L
    $artifactCount = 0L
    $stamps = @{}
    foreach ($file in Get-ChildItem $path -File -Recurse -Force -ErrorAction SilentlyContinue) {
        $bytes += [long]$file.Length
        if ($file.FullName -match '[\\/]_deps[\\/]') { $dependencyBytes += [long]$file.Length }
        if ($CollectArtifacts -and (Test-ProducedArtifact $file)) {
            $artifactBytes += [long]$file.Length
            $artifactCount++
        }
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
            $start = [Math]::Max($entry.Value.mkdir.ToUnixTimeMilliseconds(), $initialized.ToUnixTimeMilliseconds())
            $end = $entry.Value.download.ToUnixTimeMilliseconds()
            if ($end -ge $start) {
                $fetch += @{ kind = 'fetchcontent'; start = $start; end = $end }
            }
        }
    }
    @{
        path = $path
        bytes = $bytes
        dependencyBytes = $dependencyBytes
        artifacts = if ($CollectArtifacts) {
            @{ paths = @($path); bytes = $artifactBytes; count = $artifactCount }
        } else {
            @{ paths = @(); bytes = $null; count = $null }
        }
        fetch = $fetch
    }
}

function Get-CcacheStats($CountersAvailable) {
    $ccache = Get-Command ccache -ErrorAction SilentlyContinue
    if (!$ccache) {
        return @{ tool = $null; countersAvailable = $false; hits = $null; misses = $null; hitRatePercent = $null; sizeBytes = $null }
    }
    $raw = @{}
    foreach ($line in @(& $ccache.Source --print-stats 2>$null)) {
        if ($line -match '^(\S+)\s+(-?\d+)$') { $raw[$Matches[1]] = [long]$Matches[2] }
    }
    if ($LASTEXITCODE -ne 0) {
        return @{ tool = 'ccache'; countersAvailable = $false; hits = $null; misses = $null; hitRatePercent = $null; sizeBytes = $null }
    }
    $hits = [long]($raw['direct_cache_hit'] ?? 0) + [long]($raw['preprocessed_cache_hit'] ?? 0)
    $misses = [long]($raw['cache_miss'] ?? 0)
    $requests = $hits + $misses
    @{
        tool = 'ccache'
        countersAvailable = [bool]$CountersAvailable
        hits = if ($CountersAvailable) { $hits } else { $null }
        misses = if ($CountersAvailable) { $misses } else { $null }
        hitRatePercent = if ($CountersAvailable -and $requests) { [Math]::Round(100.0 * $hits / $requests, 2) } else { $null }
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
    if ([string]::IsNullOrWhiteSpace($JobName)) { throw '-JobName is required for Initialize.' }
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
        cacheStatsResetAtUtc = $null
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
    try {
        def lock = new Object()
        def starts = Collections.synchronizedMap(new IdentityHashMap())
        def write = { kind, start, end ->
            try {
                synchronized (lock) { new File(path).append("${kind}\t-\t${start}\t${end}\n", 'UTF-8') }
            } catch (Throwable error) {
                logger.warn("Build metrics collection failed: ${error.message}")
            }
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
    } catch (Throwable error) {
        logger.warn("Build metrics initialization failed: ${error.message}")
    }
}
'@
    return
}

$state = Read-State
if ($Action -eq 'MeasureIncremental') {
    if (!$BuildDirectory) { throw '-BuildDirectory is required for MeasureIncremental.' }
    $buildPath = [IO.Path]::GetFullPath($BuildDirectory)
    $sourcePath = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot '..\..'))
    foreach ($measurement in @(
        @{ phase = 'incrementalconfigure'; command = @('-S', $sourcePath, '-B', $buildPath) },
        @{
            phase = 'incrementalbuild'
            command = @('--build', $buildPath) +
                $(if ($BuildConfiguration) { @('--config', $BuildConfiguration) } else { @() }) +
                $(if ($BuildTargets) { @('--target') + $BuildTargets } else { @() })
        }
    )) {
        $started = [DateTimeOffset]::UtcNow.ToUnixTimeMilliseconds()
        $exitCode = 1
        try {
            $arguments = @($measurement.command)
            & cmake @arguments
            $exitCode = $LASTEXITCODE
        } finally {
            $finished = [DateTimeOffset]::UtcNow.ToUnixTimeMilliseconds()
            $key = $measurement.phase
            if (!$state.phases.Contains($key)) { $state.phases[$key] = @{ milliseconds = 0L; active = $null } }
            $state.phases[$key].milliseconds = [long]$state.phases[$key].milliseconds + $finished - $started
            $state.phases[$key].succeeded = $exitCode -eq 0
            Save-State $state
        }
        if ($exitCode -ne 0) { throw "Incremental CMake $($measurement.phase) failed with exit code $exitCode." }
    }
    return
}

if ($Action -eq 'ResetCache') {
    $ccache = Get-Command ccache -ErrorAction SilentlyContinue
    if (!$ccache) { throw 'ccache is unavailable; compiler cache counters were not reset.' }
    & $ccache.Source --zero-stats
    if ($LASTEXITCODE -ne 0) { throw "ccache --zero-stats failed with exit code $LASTEXITCODE." }
    $state.cacheStatsResetAtUtc = [DateTimeOffset]::UtcNow.ToString('o')
    Save-State $state
    return
}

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
        $metadata = $timing['metadata']
        $timers = $timing['timers']
        $npmMilliseconds = 0L
        if ($metadata -isnot [System.Collections.IDictionary] -or $timers -isnot [System.Collections.IDictionary] -or
            !$timers.Contains('npm') -or ![long]::TryParse([string]$timers['npm'], [ref]$npmMilliseconds)) { continue }
        $command = $metadata['command']
        $commandParts = @(
            if ($command -is [string]) {
                $command -split '\s+' | Where-Object { $_ }
            } elseif ($command -is [System.Collections.IList] -and $command.Count) {
                $command | ForEach-Object { [string]$_ } | Where-Object { $_ }
            }
        )
        $subcommand = if ($commandParts.Count -gt 1 -and $commandParts[0] -match '(^|[\\/])npm(\.cmd)?$') {
            $commandParts[1]
        } elseif ($commandParts.Count) { $commandParts[0] } else { $null }
        if ($subcommand -notin @('ci', 'install')) { continue }
        $end = ([DateTimeOffset]$file.LastWriteTimeUtc).ToUnixTimeMilliseconds()
        $dependencyIntervals += @{ kind = 'npm'; start = $end - $npmMilliseconds; end = $end }
    }
}

foreach ($entry in $automaticPhases.GetEnumerator()) {
    if (!$state.phases.Contains($entry.Key)) {
        $state.phases[$entry.Key] = @{ milliseconds = Get-UnionMilliseconds $entry.Value; active = $null }
    }
}

$disk = Get-BuildUsage $BuildDirectory $state.initializedAtUtc (!$ArtifactDirectories)
$artifacts = if ($ArtifactDirectories) { Get-ArtifactUsage $ArtifactDirectories } else { $disk.artifacts }
$dependencyIntervals += @($disk.fetch)
$phases = [ordered]@{}
$phaseStatus = [ordered]@{}
foreach ($name in @('configure', 'build', 'incrementalconfigure', 'incrementalbuild', 'artifacts', 'test')) {
    $recorded = $state.phases.Contains($name)
    $succeeded = if ($recorded -and $state.phases[$name].Contains('succeeded')) { [bool]$state.phases[$name].succeeded } else { $null }
    $phases[$name] = if ($recorded -and $succeeded -ne $false) {
        [Math]::Round([long]$state.phases[$name].milliseconds / 1000.0, 3)
    } else { $null }
    $phaseStatus[$name] = if (!$recorded) { $null } elseif ($null -eq $succeeded) { 'recorded' } elseif ($succeeded) { 'succeeded' } else { 'failed' }
}

$dependencySeconds = [ordered]@{}
foreach ($kind in @('fetchcontent', 'npm', 'gradle')) {
    $items = @($dependencyIntervals | Where-Object kind -eq $kind)
    $dependencySeconds[$kind] = if ($items.Count) {
        [Math]::Round((Get-UnionMilliseconds $items) / 1000.0, 3)
    } elseif ($kind -eq 'fetchcontent' -and $null -ne $disk.bytes) { 0.0 }
    else { $null }
}

$cacheStatsResetAtUtc = if ($state.Contains('cacheStatsResetAtUtc')) { $state.cacheStatsResetAtUtc } else { $null }
$cache = Get-CcacheStats ($null -ne $cacheStatsResetAtUtc)
$cache['countersResetAtUtc'] = $cacheStatsResetAtUtc
$phaseLabels = if ($PhaseProfile -eq 'Android') {
    [ordered]@{
        configure = 'Gradle project configuration (included in invocation timings)'
        build = 'Playground/native plugin Gradle invocation (includes configuration)'
        incrementalconfigure = 'Incremental configure time'
        incrementalbuild = 'Incremental build time'
        artifacts = 'Unit-test artifact pipeline'
        test = 'Test time'
    }
} else {
    [ordered]@{
        configure = 'Clean configure time'
        build = 'Clean build time'
        incrementalconfigure = 'Incremental configure time'
        incrementalbuild = 'Incremental build time'
        artifacts = 'Artifact pipeline time'
        test = 'Test time'
    }
}
$report = [ordered]@{
    schemaVersion = 2
    generatedAtUtc = [DateTimeOffset]::UtcNow.ToString('o')
    job = @{ name = $state.jobName; workflow = $env:GITHUB_WORKFLOW; runnerOs = $env:RUNNER_OS; commit = $env:GITHUB_SHA }
    phases = $phases
    phaseStatus = $phaseStatus
    phaseLabels = $phaseLabels
    compilerCache = $cache
    dependencies = [ordered]@{
        seconds = if ($dependencyIntervals.Count) { [Math]::Round((Get-UnionMilliseconds $dependencyIntervals) / 1000.0, 3) } else { $null }
        fetchContentSeconds = $dependencySeconds.fetchcontent
        npmSeconds = $dependencySeconds.npm
        gradleSeconds = $dependencySeconds.gradle
        gradleScope = 'dependency graph resolution only; artifact download time unavailable'
    }
    diskUsage = [ordered]@{
        buildDirectory = $disk.path
        buildDirectoryBytes = $disk.bytes
        dependencyDirectoriesBytes = $disk.dependencyBytes
        producedArtifactDirectories = $artifacts.paths
        producedArtifactBytes = $artifacts.bytes
        producedArtifactCount = $artifacts.count
        producedBinariesBytes = $null
    }
}

$parent = Split-Path -Parent $OutputFile
if ($parent) { [IO.Directory]::CreateDirectory($parent) | Out-Null }
Write-Text $OutputFile ($report | ConvertTo-Json -Depth 6)
Save-State $state

$hitRate = if ($null -ne $cache.hitRatePercent) { "$($cache.hitRatePercent)%" } else { 'not available' }
$artifactRow = if ($null -ne $phases.artifacts) {
    "| $($phaseLabels.artifacts) | $(Format-Duration $phases.artifacts) |`n"
} else {
    ''
}
$incrementalConfigure = if ($phaseStatus.incrementalconfigure -eq 'failed') { 'failed (duration omitted)' } else { Format-Duration $phases.incrementalconfigure }
$incrementalBuild = if ($phaseStatus.incrementalbuild -eq 'failed') { 'failed (duration omitted)' } else { Format-Duration $phases.incrementalbuild }
$summary = @"
## Build metrics

| Metric | Value |
| --- | ---: |
| $($phaseLabels.configure) | $(Format-Duration $phases.configure) |
| $($phaseLabels.build) | $(Format-Duration $phases.build) |
| $($phaseLabels.incrementalconfigure) | $incrementalConfigure |
| $($phaseLabels.incrementalbuild) | $incrementalBuild |
$artifactRow| $($phaseLabels.test) | $(Format-Duration $phases.test) |
| Dependency time (all) | $(Format-Duration $report.dependencies.seconds) |
| FetchContent downloads | $(Format-Duration $dependencySeconds.fetchcontent) |
| npm install | $(Format-Duration $dependencySeconds.npm) |
| Gradle dependency graph resolution | $(Format-Duration $dependencySeconds.gradle) |
| Compiler cache hits | $($cache.hits ?? 'not available') |
| Compiler cache misses | $($cache.misses ?? 'not available') |
| Compiler cache hit rate | $hitRate |
| Compiler cache size | $(Format-Size $cache.sizeBytes) |
| Build directory | $(Format-Size $disk.bytes) |
| Build directory _deps | $(Format-Size $disk.dependencyBytes) |
| Produced executables/libraries | $(Format-Size $artifacts.bytes) ($($artifacts.count ?? 'not available') files) |

FetchContent download time comes from CMake population stamps. Gradle measures dependency graph resolution; artifact download time is unavailable. Compiler cache counters require a successful reset recorded by this job; cache size is independent. Produced executables/libraries is an aggregate build-output footprint; final binary size remains a separate measurement. Build-directory usage includes intermediates and is not a produced-binary size measurement.

"@
if ($env:GITHUB_STEP_SUMMARY) { Write-Text $env:GITHUB_STEP_SUMMARY $summary -Append }
else { Write-Output $summary }
