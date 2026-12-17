# Nullus dependency bootstrap

This script prepares every third-party dependency the build needs. The single
source of truth is `ThirdParty/dependencies.json`; nothing else describes where
a dependency comes from.

## Dependency forms

Each manifest entry declares one `upstream` form:

| `upstream` | How it is obtained | Where it lands | Tracked in git |
| --- | --- | --- | --- |
| `available` | `(url, sha256)` archive downloaded and unpacked | `ThirdParty/.cache/<id>/<version>/src` | no |
| `installer` | vendor installer run and validated | the entry's `installRoot` | no |
| `unavailable` | adopted by hand; no reachable archive | `ThirdParty/<id>` | **yes**, pinned by `treeHash` |
| `engine-owned` | lives in engine source | the entry's `path` | yes (engine owns it) |

A build script under `ThirdParty/cmake/<id>.cmake` then decides how the prepared
payload becomes a CMake target (compiled, or exposed as a prebuilt library).

## Common commands

```text
# one dependency
SetupDependencies.bat --dependency zstd
./SetupDependencies.sh --dependency zstd

# the pinned repository-local .NET 8 SDK
SetupDependencies.bat --setup-dotnet

# fetch every `available` entry, so a later configure can run offline with
# -DNLS_THIRD_PARTY_AUTO_DOWNLOAD=OFF
SetupDependencies.bat --prepare-all
```

`.NET` is installed into the repository without touching the system `PATH`:
the script verifies the SHA-512 digest, extracts under `Tools/Dotnet/<platform>/<arch>`,
and writes a launcher at `Tools/Dotnet/dotnet.cmd` or `Tools/Dotnet/dotnet`.
That launcher delegates to `Tools/RunRepositoryDotnet.cmd` or
`Tools/RunRepositoryDotnet.sh`, which pins the SDK environment and stores CLI
state and temporary files in the ignored `build/dotnet-state` directory. Use
the repository launcher instead of invoking the SDK executable directly; a
restricted process environment may block CoreCLR startup, and the shared
launcher avoids dependence on the host user's temporary directory.
If a restricted shell reports CoreCLR `0x8007045A`, the SDK may be readable
while the shell still cannot load native DLLs. Re-run the shared launcher from
the trusted build execution boundary; do not change SDK ACLs or repeatedly
reinstall the package to work around a process sandbox.
CMake performs the same bootstrap by default; `-DNLS_AUTO_INSTALL_DOTNET=OFF`
requires a preinstalled SDK, and `NLS_DOTNET_EXECUTABLE` names an explicit one.

## Adding a library that cannot be downloaded

Use `--adopt` when there is no public archive: an SDK that ships only as a
vendor installer, an internal component, or a fork whose upstream is gone.

```text
SetupDependencies.bat --adopt mylib --from D:\path\to\payload \
    --adopt-license MIT --adopt-version 1.2.3
```

It copies the payload to `ThirdParty/mylib`, registers the entry as
`upstream: "unavailable"`, and records the whole-tree hash that
`Tests/Tools/ThirdParty/test_pristine.py` verifies on every run. Pass `--force` to
replace an existing directory.

Afterwards:

1. Fill in `license` if it still reads `NOASSERTION`.
2. Add a `build` block pointing at a `ThirdParty/cmake/<id>.cmake` script if the
   payload must become a CMake target.
3. Commit both the payload and the manifest; unlike the other forms, this one
   belongs in version control.

To recompute a hash without adopting anything:

```text
SetupDependencies.bat --hash-tree ThirdParty/mylib
```

The hash algorithm lives in `Tools/ThirdParty/payload_hash.py` and is shared by
the writer, the checker and this command, so a recorded value can never
disagree with what verification computes.

## Vendor installers

`autodesk-fbx-sdk` on Windows is the one dependency that needs an elevated
shell: Autodesk's installer is self-elevating, so a normal user session cannot
launch it. Run the installer once as administrator, then validate:

```text
ThirdParty\FBX\packages\fbx202039_fbxsdk_vs2022_win.exe /S /D=<abs>\ThirdParty\FBX\sdk\windows
SetupDependencies.bat --dependency autodesk-fbx-sdk --validate-only
```

Linux and macOS use archive/`.pkg` drops and need no elevation.
