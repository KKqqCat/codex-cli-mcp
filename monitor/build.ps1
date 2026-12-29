[CmdletBinding()]
param(
    [string]$QtRoot = 'C:\Qt\6.12.1\mingw_64',
    [string]$ToolsRoot = 'C:\Qt\Tools',
    [string]$MinGW = 'mingw1510_64',
    [switch]$Test,
    [switch]$SkipDeploy
)
$ErrorActionPreference = 'Stop'
$oldPath = $env:PATH
Push-Location -LiteralPath (Split-Path -Parent $PSScriptRoot)
try {
    $env:PATH = "$ToolsRoot\$MinGW\bin;$QtRoot\bin;$ToolsRoot\CMake_64\bin;$ToolsRoot\Ninja;$oldPath"
    $qtDeploy = Join-Path $QtRoot 'bin\windeployqt.exe'
    if (!(Test-Path -LiteralPath $qtDeploy)) { throw "Missing Qt tools in $QtRoot" }
    & npm.cmd run build
    if ($LASTEXITCODE) { throw 'TypeScript build failed' }
    $testing = if ($Test) { 'ON' } else { 'OFF' }
    & cmake.exe -S monitor -B monitor/build -G Ninja -DCMAKE_BUILD_TYPE=Release "-DCMAKE_PREFIX_PATH=$QtRoot" "-DBUILD_TESTING=$testing"
    if ($LASTEXITCODE) { throw 'CMake configuration failed' }
    & cmake.exe --build monitor/build --parallel 4
    if ($LASTEXITCODE) { throw 'C++ build failed' }
    if ($Test) {
        & ctest.exe --test-dir monitor/build --output-on-failure
        $testResult = $LASTEXITCODE
        if (Test-Path -LiteralPath monitor/build/test-results.txt) {
            Get-Content -LiteralPath monitor/build/test-results.txt -Encoding UTF8
        }
        if ($testResult) { throw 'Qt integration tests failed' }
    }
    if (!$SkipDeploy) {
        $out = Join-Path $PSScriptRoot 'console'
        $exe = Join-Path $out 'CodexCliMcpConsole.exe'
        if (Get-Process -Name CodexCliMcpConsole -ErrorAction SilentlyContinue | Where-Object { $_.Path -eq $exe }) {
            throw 'Exit Codex CLI MCP Console from the system tray before replacing its files.'
        }
        New-Item -ItemType Directory -Path $out -Force | Out-Null
        Copy-Item -LiteralPath 'monitor\build\CodexCliMcpConsole.exe' -Destination $exe -Force
        & $qtDeploy --release --no-translations --no-opengl-sw --no-system-d3d-compiler --no-system-dxc-compiler --compiler-runtime --skip-plugin-types generic,tls,networkinformation --dir $out $exe
        if ($LASTEXITCODE) { throw 'Qt deployment failed' }
        Write-Output "Ready: $exe"
    }
} finally {
    $env:PATH = $oldPath
    Pop-Location
}
