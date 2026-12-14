param(
    [Parameter(Mandatory)][string] $WorkDir
)

$ErrorActionPreference = 'Stop'
$PSNativeCommandUseErrorActionPreference = $true

$script = Join-Path $PSScriptRoot 'binary-size.ps1'
$base = Join-Path $WorkDir 'base'
$head = Join-Path $WorkDir 'head'
$report = Join-Path $WorkDir 'report'

Remove-Item -LiteralPath $WorkDir -Recurse -Force -ErrorAction SilentlyContinue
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

Write-Host 'Linux extensionless ELF and GNU binutils reporting passed.'
