# Compares PE or ELF files in -Base and -Head, two builds made with the same configuration, and
# writes report.json and report.md to -OutDir. Reports the change in file size and sections.
# For PE, a linker map adds the largest changes by static library and symbol. For ELF, an unstripped
# copy under unstripped/<name> adds symbol changes using LLVM or GNU binutils. Under GitHub Actions,
# also appends report.md to the job summary and annotates changes above the thresholds. The report
# is advisory; the script fails only when nothing can be measured.
param(
    [Parameter(Mandatory)][string] $Base,
    [Parameter(Mandatory)][string] $Head,
    [Parameter(Mandatory)][string] $OutDir,
    [string] $BaseSha = '',
    [string] $HeadSha = '',
    [string] $Configuration = '',
    [string] $LlvmBin = '',
    [int] $Top = 20
)

$ErrorActionPreference = 'Stop'
$invariant = [Globalization.CultureInfo]::InvariantCulture
# notice: a change of 1% or 64 KiB either way. scrutiny (growth) and shrink: a change of 5% or 1 MiB.
$thresholds = [ordered]@{ noticePercent = 1; noticeBytes = 64KB; scrutinyPercent = 5; scrutinyBytes = 1MB }
$groupPattern = [regex]::new('^\s*([0-9A-Fa-f]{4}):([0-9A-Fa-f]{8})\s+([0-9A-Fa-f]{8})H\s+\S', 'Compiled')
$symbolPattern = [regex]::new('^\s*([0-9A-Fa-f]{4}):([0-9A-Fa-f]{8})\s+(\S+)\s+[0-9A-Fa-f]{8,16}\s+(?:f\s+)?(?:i\s+)?(\S.*?)\s*$', 'Compiled')

function Format-Delta([long] $bytes) {
    $sign = if ($bytes -lt 0) { '-' } elseif ($bytes -gt 0) { '+' } else { '' }
    $abs = [Math]::Abs($bytes)
    if ($abs -ge 1MB) { return $sign + ($abs / 1MB).ToString('F2', $invariant) + ' MiB' }
    if ($abs -ge 1KB) { return $sign + ($abs / 1KB).ToString('F1', $invariant) + ' KiB' }
    "$sign$abs B"
}

function Format-Count([long] $value) { $value.ToString('N0', $invariant) }

function Format-Percent([double] $value) { $value.ToString('+0.00;-0.00;0.00', $invariant) + '%' }

function New-SizeMap { [Collections.Generic.Dictionary[string, long]]::new([StringComparer]::Ordinal) }

function Get-ElfTool([string] $llvmName, [string] $gnuName, [switch] $Optional) {
    if ($LlvmBin) {
        foreach ($file in $llvmName, "$llvmName.exe") {
            $path = Join-Path $LlvmBin $file
            if (Test-Path -LiteralPath $path) { return $path }
        }
        if ($Optional) { return $null }
        throw "$llvmName is not in $LlvmBin."
    }
    foreach ($name in $gnuName, $llvmName) {
        $command = Get-Command $name -ErrorAction SilentlyContinue
        if ($command) { return $command.Source }
    }
    if ($Optional) { return $null }
    throw "Neither $gnuName nor $llvmName is on PATH and -LlvmBin was not specified."
}

function Invoke-ElfTool([string] $tool, [string[]] $arguments) {
    $output = @(& $tool @arguments 2>&1)
    if ($LASTEXITCODE -ne 0) { throw "$([IO.Path]::GetFileName($tool)) failed: $($output -join "`n")" }
    $output
}

function Get-ImageFormat([string] $path) {
    $stream = [IO.File]::OpenRead($path)
    try {
        $magic = [byte[]]::new(4)
        if ($stream.Read($magic, 0, $magic.Length) -lt $magic.Length) { return $null }
        if ($magic[0] -eq 0x4D -and $magic[1] -eq 0x5A) { return 'pe' }
        if ($magic[0] -eq 0x7F -and $magic[1] -eq 0x45 -and $magic[2] -eq 0x4C -and $magic[3] -eq 0x46) { return 'elf' }
        $null
    } finally {
        $stream.Dispose()
    }
}

# File size of each PE section, plus the headers and anything after the last section.
function Get-PeSections([string] $path) {
    $bytes = [IO.File]::ReadAllBytes($path)
    $pe = if ($bytes.Length -ge 0x40) { [BitConverter]::ToInt32($bytes, 0x3C) } else { -1 }
    if ($pe -lt 0 -or $pe + 24 -gt $bytes.Length -or [BitConverter]::ToUInt32($bytes, $pe) -ne 0x4550) { throw "$path is not a PE image." }
    $table = $pe + 24 + [BitConverter]::ToUInt16($bytes, $pe + 20)
    $sizes = New-SizeMap
    $sizes['[headers and other]'] = $bytes.Length
    for ($i = 0; $i -lt [BitConverter]::ToUInt16($bytes, $pe + 6); $i++) {
        $size = [long][BitConverter]::ToUInt32($bytes, $table + 40 * $i + 16)
        $sizes[[Text.Encoding]::ASCII.GetString($bytes, $table + 40 * $i, 8).TrimEnd([char]0)] += $size
        $sizes['[headers and other]'] -= $size
    }
    $sizes
}

function Get-ElfSections([string] $path) {
    $sizes = New-SizeMap
    $tool = Get-ElfTool 'llvm-size' 'size'
    foreach ($line in Invoke-ElfTool $tool @('--format=sysv', '--radix=10', $path)) {
        if ($line -match '^\s*(\S+)\s+(\d+)\s+\d+\s*$' -and $matches[1] -ne 'section') {
            $sizes[$matches[1]] += [long]$matches[2]
        }
    }
    if ($sizes.Count -eq 0) { throw "$([IO.Path]::GetFileName($tool)) reported no sections for $path." }
    $sizes
}

function Get-Sections([string] $path) {
    switch (Get-ImageFormat $path) {
        'elf' { Get-ElfSections $path; break }
        'pe' { Get-PeSections $path; break }
        default { throw "$path is not a PE or ELF image." }
    }
}

# Symbol sizes from an MSVC linker map. A symbol extends to the next symbol in the same section, but
# not past the end of its section group (for example .text$mn), so padding and unnamed data at the
# end of a group aren't attributed to the last symbol. Aliases and folded functions share an
# address; the first name in ordinal order gets the size.
function Read-Map([string] $path, [string] $owner) {
    $groups = [Collections.Generic.List[object]]::new()
    $entries = [Collections.Generic.List[object]]::new()
    $inSymbols = $false
    foreach ($line in [IO.File]::ReadLines($path)) {
        if (-not $inSymbols) {
            $inSymbols = $line -match '^\s*Address\s+Publics by Value'
            $m = $groupPattern.Match($line)
            if ($m.Success) {
                $start = [Convert]::ToInt64($m.Groups[2].Value, 16)
                $groups.Add([pscustomobject]@{ Section = [Convert]::ToInt32($m.Groups[1].Value, 16); Start = $start; End = $start + [Convert]::ToInt64($m.Groups[3].Value, 16) })
            }
            continue
        }
        $m = $symbolPattern.Match($line)
        if (-not $m.Success) { continue }
        $section = [Convert]::ToInt32($m.Groups[1].Value, 16)
        # $LN and $N are labels inside functions; their bytes belong to the enclosing function.
        if ($section -eq 0 -or $m.Groups[3].Value -match '^\$L?N\d+$') { continue }
        $object = $m.Groups[4].Value
        $library = if ($object.StartsWith('<')) { $object } elseif ($object.Contains(':')) { $object.Substring(0, $object.IndexOf(':')) } else { $owner }
        # String literal names include a hash of the whole string; drop it so an edited string keeps its name.
        $name = $m.Groups[3].Value -replace '^(\?\?_C@_[0-9A-P]+@)[A-P]+@', '$1'
        $entries.Add([pscustomobject]@{ Section = $section; Offset = [Convert]::ToInt64($m.Groups[2].Value, 16); Name = $name; Library = $library })
    }
    if ($entries.Count -eq 0) { throw "$path has no symbols." }

    $keys = [string[]]::new($entries.Count)
    $order = [int[]]::new($entries.Count)
    for ($i = 0; $i -lt $entries.Count; $i++) {
        $keys[$i] = "{0:X4}{1:X8} {2}`t{3}" -f $entries[$i].Section, $entries[$i].Offset, $entries[$i].Name, $entries[$i].Library
        $order[$i] = $i
    }
    [Array]::Sort($keys, $order, [StringComparer]::Ordinal)
    $groups = @($groups | Sort-Object Section, Start)

    $symbols = New-SizeMap
    $libraries = New-SizeMap
    $k = 0
    for ($i = 0; $i -lt $order.Length; $i++) {
        $e = $entries[$order[$i]]
        $previous = if ($i -gt 0) { $entries[$order[$i - 1]] }
        if ($previous -and $previous.Section -eq $e.Section -and $previous.Offset -eq $e.Offset) { continue }
        $j = $i + 1
        while ($j -lt $order.Length -and $entries[$order[$j]].Section -eq $e.Section -and $entries[$order[$j]].Offset -eq $e.Offset) { $j++ }
        while ($k -lt $groups.Count -and ($groups[$k].Section -lt $e.Section -or ($groups[$k].Section -eq $e.Section -and $groups[$k].End -le $e.Offset))) { $k++ }
        $end = if ($k -lt $groups.Count -and $groups[$k].Section -eq $e.Section -and $groups[$k].Start -le $e.Offset) { $groups[$k].End } else { $e.Offset }
        if ($j -lt $order.Length -and $entries[$order[$j]].Section -eq $e.Section) { $end = [Math]::Min($end, $entries[$order[$j]].Offset) }
        $symbols["$($e.Name)`t$($e.Library)"] += $end - $e.Offset
        $libraries[$e.Library] += $end - $e.Offset
    }
    @{ symbols = $symbols; libraries = $libraries }
}

function Read-ElfSymbols([string] $path) {
    $symbols = New-SizeMap
    $tool = Get-ElfTool 'llvm-nm' 'nm'
    foreach ($line in Invoke-ElfTool $tool @('--print-size', '--size-sort', '--format=posix', '--defined-only', $path)) {
        if ($line -match '^(\S+)\s+\S\s+[0-9A-Fa-f]+\s+([0-9A-Fa-f]+)\s*$') {
            $size = [Convert]::ToInt64($matches[2], 16)
            if ($size -gt 0) { $symbols[$matches[1]] += $size }
        }
    }
    if ($symbols.Count -eq 0) { throw "$([IO.Path]::GetFileName($tool)) reported no sized symbols for $path." }
    $symbols
}

function Compare-Sizes($baseSizes, $headSizes, [switch] $All) {
    $names = [Collections.Generic.HashSet[string]]::new([string[]]@($baseSizes.Keys), [StringComparer]::Ordinal)
    $names.UnionWith([string[]]@($headSizes.Keys))
    $rows = foreach ($name in $names) {
        $b = [long]$baseSizes[$name]
        $h = [long]$headSizes[$name]
        if ($All -or $b -ne $h) { [pscustomobject][ordered]@{ name = $name; base = $b; head = $h; delta = $h - $b } }
    }
    @($rows | Sort-Object @{ Expression = { [Math]::Abs($_.delta) }; Descending = $true }, name)
}

function Get-Level([long] $delta, [double] $percent) {
    $abs = [Math]::Abs($delta)
    if ([Math]::Abs($percent) -ge $thresholds.scrutinyPercent -or $abs -ge $thresholds.scrutinyBytes) { return $(if ($delta -gt 0) { 'scrutiny' } else { 'shrink' }) }
    if ([Math]::Abs($percent) -ge $thresholds.noticePercent -or $abs -ge $thresholds.noticeBytes) { return 'notice' }
    'ok'
}

$binaries = [Collections.Generic.List[object]]::new()
$missing = [Collections.Generic.List[object]]::new()
$baseFiles, $headFiles = @{}, @{}
Get-ChildItem -LiteralPath $Base -File | Where-Object { Get-ImageFormat $_.FullName } | ForEach-Object { $baseFiles[$_.Name] = $_ }
Get-ChildItem -LiteralPath $Head -File | Where-Object { Get-ImageFormat $_.FullName } | ForEach-Object { $headFiles[$_.Name] = $_ }
foreach ($name in @($baseFiles.Keys) + @($headFiles.Keys) | Sort-Object -Unique) {
    $b = $baseFiles[$name]
    $h = $headFiles[$name]
    if (-not $b -or -not $h) {
        $missing.Add([ordered]@{ name = $name; side = $(if ($b) { 'head' } else { 'base' }) })
        continue
    }
    $baseFormat = Get-ImageFormat $b.FullName
    $headFormat = Get-ImageFormat $h.FullName
    if ($baseFormat -ne $headFormat) { throw "$name changed from $baseFormat to $headFormat." }
    $percent = 100.0 * ($h.Length - $b.Length) / $b.Length
    $entry = [ordered]@{
        name = $name
        base = [ordered]@{ file = $b.FullName; size = $b.Length }
        head = [ordered]@{ file = $h.FullName; size = $h.Length }
        delta = $h.Length - $b.Length
        percent = [Math]::Round($percent, 4)
        level = Get-Level ($h.Length - $b.Length) $percent
        breakdown = [ordered]@{ sections = Compare-Sizes (Get-Sections $b.FullName) (Get-Sections $h.FullName) -All }
        errors = @()
    }
    if ($baseFormat -eq 'elf') {
        $baseUnstripped = Join-Path (Join-Path $Base 'unstripped') $name
        $headUnstripped = Join-Path (Join-Path $Head 'unstripped') $name
        if ((Test-Path -LiteralPath $baseUnstripped) -and (Test-Path -LiteralPath $headUnstripped)) {
            $entry.breakdown.symbols = @(Compare-Sizes (Read-ElfSymbols $baseUnstripped) (Read-ElfSymbols $headUnstripped) | Select-Object -First $Top)
        } else {
            $entry.errors = @('No unstripped copy is under unstripped/ on both sides; only sections are reported.')
        }
    } else {
        $baseMap = [IO.Path]::ChangeExtension($b.FullName, '.map')
        $headMap = [IO.Path]::ChangeExtension($h.FullName, '.map')
        if ((Test-Path -LiteralPath $baseMap) -and (Test-Path -LiteralPath $headMap)) {
            $owner = [IO.Path]::GetFileNameWithoutExtension($name)
            $baseSymbols = Read-Map $baseMap $owner
            $headSymbols = Read-Map $headMap $owner
            $entry.breakdown.targets = @(Compare-Sizes $baseSymbols.libraries $headSymbols.libraries | Select-Object -First $Top)
            $entry.breakdown.symbols = @(Compare-Sizes $baseSymbols.symbols $headSymbols.symbols | Select-Object -First $Top)
        } else {
            $entry.errors = @('No linker map next to both binaries; only sections are reported.')
        }
    }
    $binaries.Add($entry)
}
if ($binaries.Count -eq 0) { throw "No PE or ELF binary is in both $Base and $Head." }

# Symbol names are "<decorated name><tab><library>". Show undecorated names when undname is available.
$peSymbolRows = @($binaries | Where-Object { (Get-ImageFormat $_.base.file) -eq 'pe' } | ForEach-Object { $_.breakdown.symbols } | Where-Object { $_ })
$display = @{}
$decorated = @($peSymbolRows | ForEach-Object { $_.name.Split("`t")[0] } | Sort-Object -Unique)
$vswhere = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
$undname = if ($decorated.Count -and (Test-Path -LiteralPath $vswhere)) {
    & $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -find 'VC\Tools\MSVC\**\bin\Hostx64\x64\undname.exe' | Select-Object -First 1
}
if ($undname) {
    $list = Join-Path ([IO.Path]::GetTempPath()) "binary-size-names-$PID.txt"
    [IO.File]::WriteAllLines($list, [string[]]$decorated)
    # 0x8286: no return types, access specifiers, calling conventions or class/struct keywords.
    $undecorated = @(& $undname 0x8286 $list)
    $undnameExit = $LASTEXITCODE
    Remove-Item -LiteralPath $list
    for ($i = 0; $undnameExit -eq 0 -and $undecorated.Count -eq $decorated.Count -and $i -lt $decorated.Count; $i++) {
        # String literals all undecorate to `string', and undname prints ?? for parts it can't decode;
        # keep the decorated name for those.
        if ($undecorated[$i] -notmatch '^`string''|\?\?') { $display[$decorated[$i]] = $undecorated[$i] }
    }
}
foreach ($row in $peSymbolRows) {
    $name, $library = $row.name.Split("`t")
    $suffix = if ($library) { " ($library)" }
    $row | Add-Member -NotePropertyName display -NotePropertyValue "$(if ($display[$name]) { $display[$name] } else { $name })$suffix"
}

$elfRows = @($binaries | Where-Object { (Get-ImageFormat $_.base.file) -eq 'elf' } | ForEach-Object { $_.breakdown.symbols } | Where-Object { $_ })
$elfNameSet = [Collections.Generic.HashSet[string]]::new([StringComparer]::Ordinal)
foreach ($row in $elfRows) {
    $row | Add-Member -NotePropertyName display -NotePropertyValue $row.name
    [void]$elfNameSet.Add($row.name)
}
$elfNames = [string[]]@($elfNameSet)
[Array]::Sort($elfNames, [StringComparer]::Ordinal)
if ($elfNames.Count) {
    $cxxfilt = Get-ElfTool 'llvm-cxxfilt' 'c++filt' -Optional
    if ($cxxfilt) {
        $demangled = @($elfNames | & $cxxfilt)
        if ($LASTEXITCODE -eq 0 -and $demangled.Count -eq $elfNames.Count) {
            $elfDisplay = [Collections.Generic.Dictionary[string, string]]::new([StringComparer]::Ordinal)
            for ($i = 0; $i -lt $elfNames.Count; $i++) { $elfDisplay[$elfNames[$i]] = $demangled[$i] }
            foreach ($row in $elfRows) { $row.display = $elfDisplay[$row.name] }
        }
    }
}

$levelText = @{ ok = 'ok'; notice = 'notice'; scrutiny = '**scrutiny**'; shrink = '**large shrink**' }
$commits = if ($BaseSha -and $HeadSha) { " Base ``$($BaseSha.Substring(0, [Math]::Min(12, $BaseSha.Length)))``, head ``$($HeadSha.Substring(0, [Math]::Min(12, $HeadSha.Length)))``." }
$md = [Collections.Generic.List[string]]::new()
$md.AddRange([string[]]@(
    '## Binary size', '',
    "$Configuration.$commits Notice at a change of 1% or 64 KiB; scrutiny at growth of 5% or 1 MiB; large shrink at 5% or 1 MiB. Advisory only.".TrimStart('.', ' '), '',
    '| Binary | Base | Head | Change | Level |', '|---|---:|---:|---:|---|'))
foreach ($entry in $binaries) {
    $md.Add("| $($entry.name) | $(Format-Count $entry.base.size) | $(Format-Count $entry.head.size) | $(Format-Delta $entry.delta) ($(Format-Percent $entry.percent)) | $($levelText[$entry.level]) |")
}
foreach ($m in $missing) { $md.Add("| $($m.name) | | | missing in $($m.side) | |") }
$titles = [ordered]@{ sections = 'Section'; targets = 'Library'; symbols = 'Symbol' }
foreach ($entry in $binaries) {
    foreach ($source in $titles.Keys | Where-Object { $entry.breakdown.Contains($_) }) {
        $summary = if ($source -eq 'sections') { 'size by section' } else { "largest changes by $($titles[$source].ToLowerInvariant())" }
        $md.AddRange([string[]]@('', "<details><summary>$($entry.name): $summary</summary>", ''))
        $rows = @($entry.breakdown[$source])
        if ($rows.Count -eq 0) { $md.Add('No change.') } else { $md.AddRange([string[]]@("| $($titles[$source]) | Base | Head | Change |", '|---|---:|---:|---:|')) }
        foreach ($row in $rows) {
            $label = if ($row.PSObject.Properties['display']) { $row.display } else { $row.name }
            $md.Add('| `` ' + $label.Replace('|', '\|') + ' `` | ' + "$(Format-Count $row.base) | $(Format-Count $row.head) | $(Format-Delta $row.delta) |")
        }
        $md.AddRange([string[]]@('', '</details>'))
    }
    foreach ($e in $entry.errors) { $md.AddRange([string[]]@('', $e)) }
}
$markdown = ($md -join "`n") + "`n"

$report = [ordered]@{
    tool = [ordered]@{ name = '.github/scripts/binary-size.ps1' }
    generatedAt = [DateTime]::UtcNow.ToString('o')
    configuration = $Configuration
    base = [ordered]@{ path = (Resolve-Path -LiteralPath $Base).Path; sha = $BaseSha }
    head = [ordered]@{ path = (Resolve-Path -LiteralPath $Head).Path; sha = $HeadSha }
    thresholds = $thresholds
    top = $Top
    binaries = $binaries
    missing = $missing
}
New-Item -ItemType Directory -Force -Path $OutDir | Out-Null
[IO.File]::WriteAllText((Join-Path $OutDir 'report.json'), ($report | ConvertTo-Json -Depth 8))
[IO.File]::WriteAllText((Join-Path $OutDir 'report.md'), $markdown)
Write-Host $markdown

if ($env:GITHUB_ACTIONS -eq 'true') {
    if ($env:GITHUB_STEP_SUMMARY) { [IO.File]::AppendAllText($env:GITHUB_STEP_SUMMARY, $markdown) }
    foreach ($entry in $binaries | Where-Object { $_.level -ne 'ok' }) {
        $change = "$(Format-Delta $entry.delta) ($(Format-Percent $entry.percent)), from $(Format-Count $entry.base.size) to $(Format-Count $entry.head.size) bytes"
        $largestRows = if ($entry.breakdown.targets) { $entry.breakdown.targets } else { $entry.breakdown.symbols }
        $largest = @($largestRows | Where-Object { $_ } | Select-Object -First 3 | ForEach-Object { "$($_.name) $(Format-Delta $_.delta)" }) -join ', '
        $where = if ($largest) { " Largest changes: $largest." }
        $kind, $text = switch ($entry.level) {
            'scrutiny' { 'warning', "$($entry.name) $change. That's above the scrutiny threshold; explain the growth in the pull request description.$where" }
            'shrink' { 'warning', "$($entry.name) $change. That's a large shrink; confirm nothing was removed by mistake.$where" }
            default { 'notice', "$($entry.name) $change.$where" }
        }
        Write-Host "::$kind title=Binary size::$($text.Replace('%', '%25'))"
    }
    foreach ($m in $missing) { Write-Host "::warning title=Binary size::$($m.name) is missing in the $($m.side) build." }
}
