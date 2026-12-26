#!/usr/bin/env sh
set -eu

if [ "$#" -lt 1 ]; then
    echo "Repository dotnet path is required." >&2
    exit 2
fi

dotnet_path="$1"
shift
case "$dotnet_path" in
    */*)
        if [ ! -x "$dotnet_path" ]; then
            echo "Repository dotnet executable was not found: $dotnet_path" >&2
            exit 2
        fi
        ;;
    *)
        resolved_dotnet=$(command -v "$dotnet_path" || true)
        if [ -z "$resolved_dotnet" ]; then
            echo "Dotnet command was not found: $dotnet_path" >&2
            exit 2
        fi
        dotnet_path="$resolved_dotnet"
        ;;
esac

dotnet_root=$(CDPATH= cd -- "$(dirname -- "$dotnet_path")" && pwd)
repository_root=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
dotnet_state_root="${NLS_DOTNET_STATE_ROOT:-$repository_root/build/dotnet-state}"
dotnet_cli_home="$dotnet_state_root/home"
scratch_root="$dotnet_state_root/temp"
mkdir -p "$dotnet_cli_home" "$scratch_root"
export DOTNET_ROOT="$dotnet_root"
export DOTNET_MULTILEVEL_LOOKUP=0
export DOTNET_CLI_HOME="$dotnet_cli_home"
export DOTNET_SKIP_FIRST_TIME_EXPERIENCE=1
export DOTNET_NOLOGO=1
export DOTNET_ADD_GLOBAL_TOOLS_TO_PATH=0
export NUGET_SCRATCH="$scratch_root"
export TEMP="$scratch_root"
export TMP="$scratch_root"
export TMPDIR="$scratch_root"
# Xcode's TARGETNAME leaks into MSBuild's TargetName property.
if [ -n "${XCODE_VERSION_ACTUAL:-}" ]; then
    unset TARGETNAME
fi

exec "$dotnet_path" "$@"
