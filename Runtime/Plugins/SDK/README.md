# Nullus native Binary Plugin SDK, ABI 1.1

This SDK contains only C declarations and CMake validation. Never link a Binary
Plugin to an engine implementation library. Source Plugins are a separate,
same-toolchain STATIC/OBJECT integration using `ModuleContext`.

ABI 1.1 appends `read_call_input` and `write_call_output` to the host table.
Check `NLS_PLUGIN_HOST_CAP_REQUESTS` and table capacity before using them. For
Describe (10), Inspector (11), Importer (12) and Build Processor (13) requests,
`call.value` is an opaque invocation handle. It is valid only during that call,
for that module owner. Read input with a caller-provided buffer; output is
copied immediately. JSON inputs and outputs are limited to 1 MiB and 64 levels.
`NlsPluginCall` retains its 40-byte layout. ABI 1.0 plugins receive their
negotiated host-table prefix and continue using numeric runtime events.

Requests from engine jobs execute on the host thread through TaskGraph or the
host lifecycle boundary. A queued request retains its module lease. Closing the
host cancels unentered work; callers keep borrowed build/import state alive
until an entered callback returns. Cached adapters bind a registry generation
so an old project request cannot invoke a replacement module with the same ID.

See `Examples/Plugins/AssetTools` for a real SDK-only DLL implementing all three
request adapters. Importers scan dependencies before transforming source files,
then return existing native artifact types. Build processors can add keep rules
before freeze and write namespaced data after assembly. These callbacks never
receive C++ engine objects or raw scene pointers.

The SDK emits relocatable `$ORIGIN`/`@loader_path` search paths on Unix targets.
Declare every private dynamic dependency; its complete closure is audited before
mapping and before deployment. Private ELF helpers need matching SONAMEs, and
Mach-O helpers need matching install names. Absolute development RPATHs and
loader-environment overrides are rejected. Windows plugin filenames stay stable
across Debug/Release, while runtime compatibility is checked separately.

```cmake
cmake_minimum_required(VERSION 3.22)
project(MyPlugin LANGUAGES CXX)
include("${NLS_PLUGIN_SDK_DIR}/NullusPluginSDK.cmake")
nullus_add_binary_plugin(MyPlugin MyPlugin.cpp)
```

Export exactly `NullusPlugin_QueryApi` with `NLS_PLUGIN_EXPORT` and
`NLS_PLUGIN_CALL`. Copy at most the caller's `struct_size`. Major versions must
match; minor versions append fields. Layout is pack(8), fixed-width integers,
UTF-8 pointer/length strings and opaque owner handles; never expose STL objects,
C++ exceptions or compiler RTTI. The shipped header verifies 64-bit offsets and
also compiles as C11. Current supported binary targets are little-endian x64 and
arm64, Windows PE, Linux ELF and thin macOS Mach-O; universal Mach-O is rejected.

All registration and lifecycle calls run on the host main thread. Only `log`
and the paired host `allocate/free` functions allow worker threads. Log includes
owner and phase. Input strings are borrowed for the call; registration metadata
is copied. A successful extension registration transfers callback-context
ownership to its `destroy`; failure leaves it with the caller. The plugin owns
its instance and destroys it through its own `destroy`. Never free memory with a
different allocator or use a host table/owner after session revocation.

PreEngine has no resource reader or graphics/editor services. Runtime raw reads
use caller buffers and report the required size. Declare retained paths in the
content mount's `runtimeKeep`; dynamic strings are not discovered by Cook.
Dependent libraries must be listed in `runtimeDependencies`, shipped in the
plugin's declared binary directories and built for the target. Plugins own their
C++ runtime allocations; no host CRT object crosses the ABI.

Startup may partially fail. Host registrations roll back automatically; private
threads and external resources must cooperate with `request_stop`,
`abort_startup` and `is_stopped`. These functions and `shutdown/destroy` must not
throw. Every independently executing operation must be accounted for before
`is_stopped` returns OK. `request_unload` queues work and returns immediately,
including when called inside a plugin callback. A lease cannot bypass the call
gate after Quiescing.

Restart application is the default enable/update/disable guarantee. Hot unload
requires both the manifest flag and ABI capability, successful drain and full
cleanup. Unknown references, timeouts and cleanup failures pin the mapping until
process exit. Pinned and partially loaded mappings also retain their immutable
package cache leases, including when ABI negotiation fails. A cleaned module's catalog/factory can still retain its mapping;
the current host does not promise immediate unmapping. Do not wait synchronously
for self-unload. The engine cannot
isolate or verify arbitrary native code; installation never executes package
build scripts, while explicit source-build approval authorizes those scripts.
