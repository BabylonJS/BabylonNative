param(
    [Parameter(Mandatory)][string] $LlvmBin,
    [Parameter(Mandatory)][string] $WorkDir,
    [string] $ClangTarget = 'aarch64-linux-android25'
)

$ErrorActionPreference = 'Stop'

function Get-Tool([string] $name) {
    foreach ($file in $name, "$name.exe") {
        $path = Join-Path $LlvmBin $file
        if (Test-Path -LiteralPath $path) { return $path }
    }
    throw "$name is not in $LlvmBin."
}

$clang = Get-Tool 'clang'
$script = Join-Path $PSScriptRoot 'binary-size.ps1'
$base = Join-Path $WorkDir 'base'
$head = Join-Path $WorkDir 'head'
$report = Join-Path $WorkDir 'report'

Remove-Item -LiteralPath $WorkDir -Recurse -Force -ErrorAction SilentlyContinue
New-Item -ItemType Directory (Join-Path $base 'unstripped'), (Join-Path $head 'unstripped') | Out-Null

foreach ($side in 'base', 'head') {
    $name = if ($side -eq 'base') { 'Foo' } else { 'foo' }
    $dir = if ($side -eq 'base') { $base } else { $head }
    $source = Join-Path $dir 'case.c'
    $unstripped = Join-Path (Join-Path $dir 'unstripped') 'libcase.so'
    [IO.File]::WriteAllText($source, "__attribute__((visibility(`"default`"))) int $name(void) { return 1; }`n")
    & $clang "--target=$ClangTarget" -shared -fPIC -nostdlib '-Wl,-soname,libcase.so' $source -o $unstripped
    if ($LASTEXITCODE -ne 0) { throw "clang failed for $side." }
    Copy-Item $unstripped (Join-Path $dir 'libcase.so')
}

& $script -Base $base -Head $head -OutDir $report -Configuration 'ELF case-sensitivity test' -LlvmBin $LlvmBin
$result = Get-Content (Join-Path $report 'report.json') -Raw | ConvertFrom-Json
$labels = @($result.binaries[0].breakdown.symbols.display)
if (-not ($labels -ccontains 'Foo') -or -not ($labels -ccontains 'foo')) {
    throw "Expected distinct case-sensitive Foo and foo labels; got: $($labels -join ', ')."
}

Write-Host 'ELF case-sensitive symbol labels passed.'
