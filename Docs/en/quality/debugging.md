# Debugging and Testing

This page covers the engine-side debugging entry points and the test system: how to run tests, where they belong, what CI covers, and which Windows regressions must be run locally.

## Test targets

| Target | CTest label | Purpose |
| --- | --- | --- |
| `NullusUnitTests` | `unit;behavior` | Ordinary behavior, Editor, ECS, and script plugin regressions |
| `NullusGpuTests` | `gpu` | Runs the tests in `Tests/GPU/Rendering` with a separate device lifecycle |
| `NullusBuildTests` | `build;packaging` | Independent packaging CI entry point |
| `NullusPropertyControlsTests` | `ui;properties;boundary` | Verifies that property controls depend only on UI |
| `NullusPluginTestsStatic` / `NullusPluginTestsShared` | `plugins;abi` | Static/shared linking and real plugin DLL validation |
| `NullusPerformanceTests` | `performance` | Performance and stress tests, built on demand |
| `ReflectionTest` | none | Lightweight reflection pipeline smoke tool |

`NullusPerformanceTests` is neither built nor registered with CTest by default. Repeatable, deterministic regressions belong in the unit tests; performance measurements, stress scenarios, and real-asset validation belong in the performance tests, so the default behavior suite never depends on machine state.

Place ordinary tests under their module in `Tests/Unit`. Build `NullusRegressionTests` to prepare all regular CTest executables. `NullusUnitTests` collects ordinary cases. Link boundaries, integration suites and GPU checks have dedicated executables. Use `ctest -N` to list entries, `ctest -R` to select a target and `--gtest_filter` to select cases in that executable. See `Tests/README.md` for the directory layout.

## Unit test coverage

- Asset import, database, artifacts, Prefabs, thumbnails, and resource lifetime
- Editor workflows, settings, shortcuts, input, panels, and tooling behavior
- Rendering, RHI, FrameGraph, shaders and materials, scene and visibility pipelines
- JobSystem, profiling markers, serialization, and other deterministic behavior across `Base`, `Core`, and `Engine`

Reflection and MetaParser are a specific focus, including runtime registration verification for key types, generated content verification, and integration regressions that only surface at build time.

## Running behavior tests

```powershell
cmake --preset windows-ninja -B Build-tests -DNLS_BUILD_TESTS=ON
cmake --build Build-tests --config Debug --parallel 24 --target NullusRegressionTests ReflectionTest
ctest --test-dir Build-tests -C Debug -j 4 -LE performance --output-on-failure --no-tests=error
```

`ReflectionTest` is built by that command but is a separate tool and is not part of the `behavior` label.

## Running performance tests

```powershell
cmake -S . -B Build -G "Visual Studio 17 2022" -A x64 -DNLS_BUILD_PERFORMANCE_TESTS=ON
cmake --build Build --config RelWithDebInfo --target NullusPerformanceTests
ctest --test-dir Build -C RelWithDebInfo -L performance --output-on-failure
```

Performance conclusions must come from binaries rebuilt in the target configuration, and should report repeated measurements rather than a single run.

## Responsibility boundaries

| Target | Best fit |
| --- | --- |
| `NullusUnitTests` | Machine-independent behavior assertions, subsystem contracts, fine-grained regressions |
| `NullusPerformanceTests` | Performance measurements, stress scenarios, real asset load |
| `ReflectionTest` | Pattern-level sentinel checks and the cheapest possible registration path check |

Do not let `ReflectionTest` grow a coverage list as long as the unit tests; the two will keep duplicating each other.

## Build parallelism and diagnostics

| Parameter | Effect |
| --- | --- |
| `NLS_BUILD_JOBS` | Overrides the Ninja job limit in `build_windows.bat` |
| `NLS_MSVC_MP_JOBS` | CMake option limiting `/MP` workers per project for the VS generator |
| `NLS_ENABLE_MSVC_MULTIPROCESSOR_COMPILATION=OFF` | Disables parallel compilation within VS projects. Set `NLS_BUILD_JOBS=1` for serial Ninja builds with the script |
| `NLS_ENABLE_PCH=OFF` | Disables precompiled headers to diagnose include order and macro leakage |

Precompiled headers should only carry stable base headers. Putting Assimp, ImGui, Windows, DX12, or a JSON library into the PCH hides public header coupling.

## CI coverage

| Workflow | Coverage |
| --- | --- |
| Build | Windows Release and Linux Debug run the unit executable, the other regular CTest entries and ReflectionTest with the configured CI filters. macOS Release runs packaging, property controls and ReflectionTest. |
| Checks | Namespace policy, icon manifest and generated-asset validation, and input behavior tests on three platforms; no performance or allocation benchmarks |
| Documentation | Strict handbook checks, synchronization tool tests, and Wiki export; documentation changes on `main` publish the Wiki after validation |

Windows CI runs Release only, so Windows Debug regressions are a local responsibility. Cross-platform conclusions must come from an actual run on each platform, never inferred from Windows results.

Performance tests and long-running stress runs are not part of CI; run them locally when needed.

Documentation also supports manual dispatch. Disable the `publish` input to run validation only; enable it to synchronize the Wiki from `Docs/`. If synchronization fails, inspect the Git diagnostics in the Publish wiki job.

## Debugging rendering problems

The first tool for rendering issues is a RenderDoc capture, not a desktop screenshot. See [Profiling and Graphics Debugging](profiling.md).

## Debugging script problems

Breakpoints, process attach, and hot reload troubleshooting are in [Script Debugging and Hot Reload](../scripting/debugging.md).

## Crashes and stacks

`Tools/StackDump` provides a crash stack dump tool, which must be built first:

```powershell
Tools/StackDump/StackDump.exe
```

In debug builds an assertion failure breaks directly with a call stack, which is far more useful than analyzing logs afterwards.

## Further reading

- [Profiling and Graphics Debugging](profiling.md) covers CPU and GPU time plus capture analysis.
- [Build Options](../reference/build-options.md) lists every switch.
