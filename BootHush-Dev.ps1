# Build and run the development GUI from this checkout.
[CmdletBinding(DefaultParameterSetName='Desktop')]
param(
    [Parameter(ParameterSetName='Test')][switch]$SelfTest,
    [Parameter(ParameterSetName='Build')][switch]$BuildOnly,
    [string]$Workspace,
    [string]$Python = $env:BOOTHUSH_PYTHON
)
$ErrorActionPreference = 'Stop'

# Reuse a full Python installation discovered by CMake when the only
# python.exe on PATH is the Windows Store stub.
$prefix = @()
if (-not $Python) {
    $cache = Join-Path $PSScriptRoot 'out\bhc-win64\CMakeCache.txt'
    if (Test-Path -LiteralPath $cache) {
        foreach ($entry in Select-String -LiteralPath $cache -Pattern '^_?Python3_EXECUTABLE:[^=]+=(.+)$') {
            $candidate = $entry.Matches[0].Groups[1].Value
            if (Test-Path -LiteralPath $candidate -PathType Leaf) {
                $Python = $candidate
                break
            }
        }
    }
}
if (-not $Python) {
    if (Get-Command py.exe -CommandType Application -ErrorAction SilentlyContinue) {
        $Python = 'py.exe'
        $prefix = @('-3')
    } else {
        $Python = Get-Command python.exe,python3.exe -All -CommandType Application -ErrorAction SilentlyContinue |
            Where-Object { $_.Source -notlike '*\Microsoft\WindowsApps\*' } |
            Select-Object -First 1 -ExpandProperty Source
    }
}
if (-not $Python) { throw 'Supply -Python with the path to Python 3.10 or newer with Tk.' }

$options = @()
if ($SelfTest) { $options += '--self-test' }
if ($BuildOnly) { $options += '--build-only' }
if ($Workspace) { $options += @('--workspace', $Workspace) }
& $Python @prefix -I -B (Join-Path $PSScriptRoot 'scripts\dev_launcher.py') @options
exit $LASTEXITCODE
