param(
    [Parameter(Mandatory)][string] $WorkDir
)

$ErrorActionPreference = 'Stop'
$PSNativeCommandUseErrorActionPreference = $true

$script = Join-Path $PSScriptRoot 'binary-size.ps1'
$fixture = Join-Path $WorkDir "binary-size-linux-$([Guid]::NewGuid().ToString('N'))"
$base = Join-Path $fixture 'base'
$head = Join-Path $fixture 'head'
$report = Join-Path $fixture 'report'

New-Item -ItemType Directory -Force $WorkDir | Out-Null
try {
    New-Item -ItemType Directory (Join-Path $base 'unstripped'), (Join-Path $head 'unstripped') | Out-Null

    foreach ($side in 'base', 'head') {
        $dir = if ($side -eq 'base') { $base } else { $head }
        $symbol = if ($side -eq 'base') { 'BaseOnly' } else { 'HeadOnly' }
        $source = Join-Path $dir 'case.cpp'
        $unstripped = Join-Path (Join-Path $dir 'unstripped') 'case'
        [IO.File]::WriteAllText($source, "extern `"C`" __attribute__((noinline, visibility(`"default`"))) int $symbol(volatile int* value) { return *value + 1; }`nint main() { int value = 1; return $symbol(&value); }`n")
        & clang++ -g -O2 '-Wl,--build-id=none' $source -o $unstripped
        Copy-Item $unstripped (Join-Path $dir 'case')
        & strip --strip-all (Join-Path $dir 'case')
    }

    & $script -Base $base -Head $head -OutDir $report -Configuration 'Linux ELF test'
    $result = Get-Content (Join-Path $report 'report.json') -Raw | ConvertFrom-Json
    if ($result.binaries.Count -ne 1 -or $result.binaries[0].name -ne 'case') {
        throw 'Expected one extensionless ELF binary named case.'
    }
    $labels = @($result.binaries[0].breakdown.symbols.display)
    if (-not ($labels -ccontains 'BaseOnly') -or -not ($labels -ccontains 'HeadOnly')) {
        throw "Expected BaseOnly and HeadOnly symbol changes; got: $($labels -join ', ')."
    }

    $tools = New-Item -ItemType Directory (Join-Path $fixture 'no-demangle-tools')
    $sizeTool = Join-Path $tools 'size'
    $nmTool = Join-Path $tools 'nm'
    [IO.File]::WriteAllText($sizeTool, "#!/bin/sh`nexec /usr/bin/size `"`$@`"`n")
    [IO.File]::WriteAllText($nmTool, "#!/bin/sh`nexec /usr/bin/nm `"`$@`"`n")
    & chmod +x $sizeTool $nmTool
    $path = $env:PATH
    try {
        $env:PATH = $tools
        $fallbackReport = Join-Path $fixture 'report-no-demangler'
        & $script -Base $base -Head $head -OutDir $fallbackReport -Configuration 'Linux ELF fallback test'
    } finally {
        $env:PATH = $path
    }
    $fallback = Get-Content (Join-Path $fallbackReport 'report.json') -Raw | ConvertFrom-Json
    $fallbackLabels = @($fallback.binaries[0].breakdown.symbols.display)
    if (-not ($fallbackLabels -ccontains 'BaseOnly') -or -not ($fallbackLabels -ccontains 'HeadOnly')) {
        throw "Expected raw symbol labels without c++filt; got: $($fallbackLabels -join ', ')."
    }

    Write-Host 'Linux extensionless ELF, GNU binutils and no-demangler fallback reporting passed.'
} finally {
    Remove-Item -LiteralPath $fixture -Recurse -Force -ErrorAction SilentlyContinue
}
