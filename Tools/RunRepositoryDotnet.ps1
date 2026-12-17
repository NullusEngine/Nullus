# Invoke the repository-pinned SDK with a canonical Windows environment.
# The Codex/IDE host can provide both Path and PATH. .NET/MSBuild rejects that
# duplicate pair when it materializes a child environment, so normalize it at
# the last repository-local SDK boundary instead of changing the user's PATH.
$invocationArguments = @($args)
if ($invocationArguments.Count -lt 1) {
    throw "Repository dotnet path is required."
}

$dotnetPath = [string]$invocationArguments[0]
$dotnetArguments = @()
if ($invocationArguments.Count -gt 1) {
    $dotnetArguments = @($invocationArguments[1..($invocationArguments.Count - 1)])
}

if ([System.IO.Path]::IsPathRooted($dotnetPath)) {
    if (-not (Test-Path -LiteralPath $dotnetPath -PathType Leaf)) {
        throw "Repository dotnet executable was not found: $dotnetPath"
    }
} else {
    $resolvedCommand = Get-Command -Name $dotnetPath -CommandType Application -ErrorAction SilentlyContinue |
        Select-Object -First 1
    if ($null -eq $resolvedCommand) {
        throw "Dotnet command was not found: $dotnetPath"
    }
    $dotnetPath = $resolvedCommand.Source
}

$effectivePath = [System.Environment]::GetEnvironmentVariable("Path", "Process")
if ([string]::IsNullOrWhiteSpace($effectivePath)) {
    $effectivePath = [System.Environment]::GetEnvironmentVariable("PATH", "Process")
}
if ([string]::IsNullOrWhiteSpace($effectivePath)) {
    throw "The process has no PATH/Path environment value."
}

[System.Environment]::SetEnvironmentVariable("Path", $null, "Process")
[System.Environment]::SetEnvironmentVariable("PATH", $effectivePath, "Process")
Get-ChildItem Env: |
    Where-Object { $_.Name -match "^(?i:path)$" } |
    Remove-Item -Force
$env:PATH = $effectivePath

$dotnetRoot = Split-Path -Parent $dotnetPath
$repositoryRoot = Split-Path -Parent $PSScriptRoot
$dotnetStateRoot = $env:NLS_DOTNET_STATE_ROOT
if ([string]::IsNullOrWhiteSpace($dotnetStateRoot)) {
    $dotnetStateRoot = Join-Path $repositoryRoot "build\dotnet-state"
} else {
    $dotnetStateRoot = [System.IO.Path]::GetFullPath($dotnetStateRoot)
}
$dotnetCliHome = Join-Path $dotnetStateRoot "home"
$scratchRoot = Join-Path $dotnetStateRoot "temp"
$env:DOTNET_ROOT = $dotnetRoot
$env:DOTNET_ROOT_X64 = $dotnetRoot
$env:DOTNET_MULTILEVEL_LOOKUP = "0"
$env:DOTNET_CLI_HOME = $dotnetCliHome
$env:DOTNET_SKIP_FIRST_TIME_EXPERIENCE = "1"
$env:DOTNET_NOLOGO = "1"
$env:DOTNET_ADD_GLOBAL_TOOLS_TO_PATH = "0"

# The SDK host is not always allowed to write under the machine temp directory:
# a sandboxed or locked-down session can deny it, which surfaces as CoreCLR failing
# to initialize or Roslyn failing to open a response file. Keep SDK state under the
# ignored build directory, separate from the SDK install path so system SDKs and
# repository SDKs use the same writable location.
[System.IO.Directory]::CreateDirectory($dotnetCliHome) | Out-Null
[System.IO.Directory]::CreateDirectory($scratchRoot) | Out-Null
$env:NUGET_SCRATCH = $scratchRoot
$env:TEMP = $scratchRoot
$env:TMP = $scratchRoot

# dotnet build starts its own MSBuild workers independently of the native
# CMake /m:1 setting. Reused workers can carry the host's duplicate Path/PATH
# environment back into a clean invocation. Keep this repository SDK boundary
# serialized as well; this does not change projects or compilation features.
if ($dotnetArguments.Count -gt 0 -and $dotnetArguments[0] -in @("build", "test", "publish", "restore", "msbuild")) {
    $dotnetArguments += @("/m:1", "/nr:false")
}

& $dotnetPath @dotnetArguments
exit $LASTEXITCODE
