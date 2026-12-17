"""Exercise the published parser without building the engine's C++ test binaries."""

import argparse
from concurrent.futures import ThreadPoolExecutor
import hashlib
import json
import os
from pathlib import Path
import platform
import re
import subprocess
import time
import unittest


def write_text(path, text):
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(text, encoding="utf-8")


class ParserFixture:
    def __init__(self, parser, base_config, artifacts, count=12):
        self.parser = parser.resolve()
        self.base_config = base_config
        self.root = artifacts.resolve()
        self.repo = Path(__file__).resolve().parents[3]
        self.config = json.loads(base_config.read_text(encoding="utf-8-sig"))
        source = self.root / "Runtime" / "Fixture"
        self.output = self.root / "Gen"
        self.headers = []
        write_text(source / "Foreign.h", '''#pragma once
#include "Reflection/Macros.h"
namespace NLS::Fixture {
STRUCT(Foreign) { GENERATED_BODY() PROPERTY() int externalValue; };
ENUM(Choice) { First, Second };
}
''')
        for index in range(count):
            header = source / f"Item{index:02}.h"
            self.headers.append(str(header))
            write_text(header, f'''#pragma once
#include "Reflection/Macros.h"
#include "Foreign.h"
namespace NLS::Fixture {{
STRUCT(Item{index:02})
{{
    GENERATED_BODY()
    PROPERTY() int value{index:02};
    PROPERTY() Foreign foreign;
    PROPERTY() Choice choice;
    FUNCTION() int Read{index:02}() const {{ return value{index:02}; }}
}};
}}
''')
        self.config.update(
            RootDir=str(self.root), SourceDir=str(source), OutputDir=str(self.output),
            TargetName="Fixture", ModuleName="Fixture", Headers=self.headers, RuntimeCatalog="",
        )
        self.config["IncludeDirs"] = [str(source)] + self.config["IncludeDirs"]
        self.environment = dict(os.environ)
        for variable in ("NLS_META_PARSER_MODE", "NLS_META_PARSER_JOBS"):
            self.environment.pop(variable, None)
        architecture = "arm64" if platform.machine().lower() in ("arm64", "aarch64") else "x64"
        system = {"Windows": "windows", "Darwin": "macos"}.get(platform.system(), "linux")
        dotnet = self.repo / "Tools" / "Dotnet" / system / architecture
        if dotnet.is_dir():
            self.environment["DOTNET_ROOT"] = str(dotnet)
        if os.name == "nt":
            native_dirs = []
            packages = self.repo / "Tools/MetaParser/ThirdParty/.nuget/packages"
            for package in ("libclang", "libclangsharp"):
                native_dirs.extend(str(path) for path in packages.glob(
                    f"{package}.runtime.win-{architecture}/*/runtimes/win-{architecture}/native"))
            self.environment["PATH"] = os.pathsep.join(native_dirs + [self.environment.get("PATH", "")])

    def run(self, mode="threads", jobs=4, name="run", extra=None, environment=None, command=None):
        config = dict(self.config, ParseMode=mode, ParseJobs=jobs)
        config.update(extra or {})
        params = self.root / f"{name}.json"
        write_text(params, json.dumps(config, indent=2))
        started = time.perf_counter()
        result = subprocess.run([*(command or [str(self.parser)]), str(params)],
                                env=dict(self.environment, **(environment or {})),
                                capture_output=True, text=True, encoding="utf-8", errors="replace", timeout=180)
        elapsed = time.perf_counter() - started
        write_text(self.root / f"{name}.log", result.stdout + result.stderr)
        return result, elapsed

    def snapshot(self):
        return {str(path.relative_to(self.output)): path.read_bytes()
                for path in self.output.rglob("*") if path.is_file()}


class ParallelParserTests(unittest.TestCase):
    fixture = None

    def success(self, mode="threads", jobs=4, name="run", extra=None):
        result, elapsed = self.fixture.run(mode, jobs, name, extra)
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        return result, elapsed

    def test_tag_metadata_on_types_fields_enums_and_functions(self):
        root = self.fixture.root / "TagMetadata"
        header = root / "Fixture.h"
        output = root / "Gen"
        write_text(header, '''#pragma once
#define CLASS(name, ...) class __attribute__((annotate("Reflection, " #__VA_ARGS__))) name
#define STRUCT(name, ...) struct __attribute__((annotate("Reflection, " #__VA_ARGS__))) name
#define ENUM(name, ...) enum class __attribute__((annotate("Reflection, " #__VA_ARGS__))) name
#define PROPERTY(...) __attribute__((annotate("Property, " #__VA_ARGS__)))
#define FUNCTION(...) __attribute__((annotate("Function, " #__VA_ARGS__)))
#define GENERATED_BODY()
namespace NLS::meta {
class MetaProperty {};
CLASS(Tag) : public MetaProperty {
public: Tag(const char*); Tag(const char*, const char*);
};
}
namespace NLS::Fixture {
ENUM(Options, Tag("SerializeAsNumber")) : unsigned { A = 1, B = A << 1 };
STRUCT(Widget, Tag("DisallowMultipleComponent")) {
    GENERATED_BODY()
    static constexpr int DefaultValue = 2;
    PROPERTY(Tag("ReadOnly", "Advanced")) int value = DefaultValue;
    FUNCTION(Tag("AssetTypeDescriptor")) static int Describe(int input = DefaultValue) { return input; }
};
}
''')
        config = {
            "RootDir": str(root), "SourceDir": str(root), "Headers": [str(header)],
            "OutputDir": str(output), "IncludeDirs": [str(root)], "UseCache": False,
        }
        result, _ = self.fixture.run(name="tag-metadata", extra=config)
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        generated = (output / "Fixture.generated.cpp").read_text(encoding="utf-8")
        self.assertIn("NLS::Fixture::Options::B", generated)
        self.assertIn("static_cast<int (*)(int)>(&NLS::Fixture::Widget::Describe)", generated)
        self.assertNotIn('"DefaultValue"', generated)
        for arguments in ('"SerializeAsNumber"', '"DisallowMultipleComponent"',
                          '"ReadOnly", "Advanced"', '"AssetTypeDescriptor"'):
            self.assertIn(f'MetaPropertyInitializer<NLS::meta::Tag>({arguments})', generated)

    def test_inherited_static_function_metadata(self):
        root = self.fixture.root / "FunctionMetadata"
        header = root / "Fixture.h"
        output = root / "Gen"
        write_text(header, '''#pragma once
#define CLASS(name, ...) class __attribute__((annotate("Reflection, " #__VA_ARGS__))) name
#define STRUCT(name, ...) struct __attribute__((annotate("Reflection, " #__VA_ARGS__))) name
#define FUNCTION(...) __attribute__((annotate("Function, " #__VA_ARGS__)))
#define GENERATED_BODY()
namespace NLS::meta {
class MetaProperty {};
CLASS(FunctionMarker) : public MetaProperty {
public: explicit FunctionMarker(const char*) {}
};
}
namespace NLS::Fixture {
template<int Value> class Base {
    FUNCTION() static int PrivateHelper() { return 0; }
public:
    FUNCTION(Inherit, ::NLS::meta::FunctionMarker("base")) static int Describe() { return Value; }
    FUNCTION(Inherit, ::NLS::meta::FunctionMarker("int")) static int Overloaded(int value) { return value; }
    FUNCTION(Inherit, ::NLS::meta::FunctionMarker("float")) static float Overloaded(float value) { return value; }
    FUNCTION(::NLS::meta::FunctionMarker("local")) static int LocalOnly() { return Value; }
    static int Unmarked() { return Value; }
};
STRUCT(Derived) : Base<7> { GENERATED_BODY() };
STRUCT(Indirect) : Derived { GENERATED_BODY() };
STRUCT(Override) : Base<7> {
    GENERATED_BODY()
    FUNCTION(::NLS::meta::FunctionMarker("override")) static int Describe() { return 8; }
};
STRUCT(Hidden) : Base<7> { GENERATED_BODY() static int Describe() { return 9; } };
}
''')
        config = {
            "RootDir": str(root), "SourceDir": str(root), "Headers": [str(header)],
            "OutputDir": str(output), "IncludeDirs": [str(root)], "UseCache": False,
        }
        result, _ = self.fixture.run(name="function-metadata", extra=config)
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        generated = (output / "Fixture.generated.cpp").read_text(encoding="utf-8")

        def registration(name):
            match = re.search(rf"void RegisterType_NLS__Fixture__{name}\(.*?\n\}}\n", generated, re.S)
            self.assertIsNotNone(match, name)
            return match.group(0)

        for name in ("Derived", "Indirect"):
            block = registration(name)
            self.assertIn(f'&NLS::Fixture::{name}::Describe', block)
            self.assertIn('MetaPropertyInitializer<NLS::meta::FunctionMarker>("base")', block)
            self.assertIn(f'static_cast<int (*)(int)>(&NLS::Fixture::{name}::Overloaded)', block)
            self.assertIn(f'static_cast<float (*)(float)>(&NLS::Fixture::{name}::Overloaded)', block)
            self.assertNotIn('"Unmarked"', block)
            self.assertNotIn('"LocalOnly"', block)
        self.assertIn('MetaPropertyInitializer<NLS::meta::FunctionMarker>("override")', registration("Override"))
        self.assertNotIn('"Describe"', registration("Hidden"))

        cached_config = dict(config, UseCache=True, CacheDirectory=str(root / "Cache"))
        first, _ = self.fixture.run(name="function-metadata-cache-first", extra=cached_config)
        self.assertEqual(first.returncode, 0, first.stdout + first.stderr)
        second, _ = self.fixture.run(name="function-metadata-cache-second", extra=cached_config)
        self.assertEqual(second.returncode, 0, second.stdout + second.stderr)
        self.assertIn("CacheHits=1", second.stdout)
        self.assertEqual(generated, (output / "Fixture.generated.cpp").read_text(encoding="utf-8"))

    def test_unknown_function_metadata_is_rejected(self):
        root = self.fixture.root / "InvalidFunctionMetadata"
        header = root / "Fixture.h"
        write_text(header, '''#pragma once
#define STRUCT(name, ...) struct __attribute__((annotate("Reflection, " #__VA_ARGS__))) name
#define FUNCTION(...) __attribute__((annotate("Function, " #__VA_ARGS__)))
#define GENERATED_BODY()
namespace NLS::Fixture {
STRUCT(Sample) { GENERATED_BODY() FUNCTION(MissingMarker) static int Describe() { return 1; } };
}
''')
        result, _ = self.fixture.run(name="invalid-function-metadata", extra={
            "RootDir": str(root), "SourceDir": str(root), "Headers": [str(header)],
            "OutputDir": str(root / "Gen"), "IncludeDirs": [str(root)], "UseCache": False,
        })
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("Unsupported FUNCTION argument `MissingMarker`", result.stdout + result.stderr)

    def test_inherit_flag_requires_static_function(self):
        root = self.fixture.root / "InvalidInheritedFunction"
        header = root / "Fixture.h"
        write_text(header, '''#pragma once
#define STRUCT(name, ...) struct __attribute__((annotate("Reflection, " #__VA_ARGS__))) name
#define FUNCTION(...) __attribute__((annotate("Function, " #__VA_ARGS__)))
#define GENERATED_BODY()
namespace NLS::Fixture {
STRUCT(Sample) { GENERATED_BODY() FUNCTION(Inherit) int Describe() const { return 1; } };
}
''')
        result, _ = self.fixture.run(name="invalid-inherited-function", extra={
            "RootDir": str(root), "SourceDir": str(root), "Headers": [str(header)],
            "OutputDir": str(root / "Gen"), "IncludeDirs": [str(root)], "UseCache": False,
        })
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("FUNCTION(Inherit) requires a static function", result.stdout + result.stderr)

    def test_ambiguous_inherited_static_function_is_rejected(self):
        root = self.fixture.root / "AmbiguousInheritedFunction"
        header = root / "Fixture.h"
        write_text(header, '''#pragma once
#define STRUCT(name, ...) struct __attribute__((annotate("Reflection, " #__VA_ARGS__))) name
#define FUNCTION(...) __attribute__((annotate("Function, " #__VA_ARGS__)))
#define GENERATED_BODY()
namespace NLS::Fixture {
struct Left { FUNCTION(Inherit) static int Describe() { return 1; } };
struct Right { FUNCTION(Inherit) static int Describe() { return 2; } };
STRUCT(Sample) : Left, Right { GENERATED_BODY() };
}
''')
        result, _ = self.fixture.run(name="ambiguous-inherited-function", extra={
            "RootDir": str(root), "SourceDir": str(root), "Headers": [str(header)],
            "OutputDir": str(root / "Gen"), "IncludeDirs": [str(root)], "UseCache": False,
        })
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("Inherited reflected static function 'NLS::Fixture::Sample::Describe' is ambiguous", result.stdout + result.stderr)

    def test_executor_output_equivalence_and_catalog_reuse(self):
        snapshots = []
        for mode, jobs in (("serial", 1), ("threads", 4), ("processes", 4)):
            result, _ = self.success(mode, jobs, name=mode)
            snapshots.append(self.fixture.snapshot())
            self.assertIn("UniqueHeaders=13", result.stdout)
            self.assertIn("Types=12", result.stdout)
        self.assertEqual(snapshots[0], snapshots[1])
        self.assertEqual(snapshots[0], snapshots[2])
        self.assertFalse(any("Foreign.generated" in path for path in snapshots[0]))
        for index in range(12):
            content = snapshots[0][f"Item{index:02}.generated.cpp"].decode("utf-8")
            self.assertIn(f'"value{index:02}"', content)
            self.assertIn(f'"Read{index:02}"', content)
            self.assertNotIn(f'"value{(index + 1) % 12:02}"', content)

    def test_unchanged_outputs_keep_timestamps(self):
        self.success(name="unchanged-first")
        before = {path: path.stat().st_mtime_ns for path in self.fixture.output.rglob("*") if path.is_file()}
        self.success("processes", name="unchanged-second")
        self.assertEqual(before, {path: path.stat().st_mtime_ns for path in before})

    def test_single_worker_and_duplicate_headers(self):
        result, _ = self.success("processes", 1, name="one-worker", extra={
            "Headers": self.fixture.headers + self.fixture.headers,
        })
        self.assertIn("UniqueHeaders=13", result.stdout)
        self.assertIn("Types=12", result.stdout)

    def test_invalid_execution_settings_fail_before_generation(self):
        for extra in ({"ParseJobs": -1}, {"ParseMode": "invalid"}):
            with self.subTest(extra=extra):
                before = self.fixture.snapshot()
                result, _ = self.fixture.run(name="invalid-options", extra=extra)
                self.assertNotEqual(result.returncode, 0)
                self.assertEqual(before, self.fixture.snapshot())

    def test_environment_overrides_and_dotnet_host(self):
        dotnet = Path(self.fixture.environment["DOTNET_ROOT"]) / ("dotnet.exe" if os.name == "nt" else "dotnet")
        if os.name == "nt":
            command = [
                "powershell.exe", "-NoLogo", "-NoProfile", "-ExecutionPolicy", "Bypass",
                "-File", str(self.fixture.repo / "Tools" / "RunRepositoryDotnet.ps1"), str(dotnet),
                str(self.fixture.parser.with_suffix(".dll")),
            ]
        else:
            command = [
                str(self.fixture.repo / "Tools" / "RunRepositoryDotnet.sh"), str(dotnet),
                str(self.fixture.parser.with_suffix(".dll")),
            ]
        result, _ = self.fixture.run("invalid", -1, name="dotnet-host", environment={
            "NLS_META_PARSER_MODE": "processes", "NLS_META_PARSER_JOBS": "2",
        }, command=command)
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        self.assertIn("Mode=processes, Jobs=2", result.stdout)

    def test_concurrent_targets_share_only_complete_stubs(self):
        fixture = ParserFixture(self.fixture.parser, self.fixture.base_config,
                                self.fixture.root / "concurrent-targets" / str(time.monotonic_ns()), count=4)
        shared_gen = fixture.root / "Runtime/Fixture/Gen"
        fixture.config["IncludeDirs"].insert(0, str(shared_gen))
        for header_path in fixture.headers:
            header = Path(header_path)
            original = header.read_text(encoding="utf-8")
            write_text(header, original.replace('#include "Reflection/Macros.h"',
                f'#include "Reflection/Macros.h"\n#include "{header.stem}.generated.h"'))
        # Each target writes to its own output, but they share Runtime stubs.
        with ThreadPoolExecutor(max_workers=2) as executor:
            tasks = [executor.submit(fixture.run, "threads", 2, f"target-{index}", {
                "OutputDir": str(fixture.root / f"Gen{index}"),
            }) for index in range(2)]
            for task in tasks:
                result, _ = task.result()
                self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        snapshots = [{str(path.relative_to(fixture.root / f"Gen{index}")): path.read_bytes()
                      for path in (fixture.root / f"Gen{index}").rglob("*") if path.is_file()}
                     for index in range(2)]
        self.assertEqual(snapshots[0], snapshots[1])

    def test_object_bridge_through_non_reflected_template_bases(self):
        fixture = ParserFixture(self.fixture.parser, self.fixture.base_config,
                                self.fixture.root / "object-template" / str(time.monotonic_ns()), count=0)
        header = fixture.root / "Runtime/Fixture/ObjectTemplate.h"
        write_text(header, '''#pragma once
#include "Object/Object.h"
#include "Reflection/Macros.h"
namespace NLS::Fixture {
class ObjectRoot : public NLS::Object {};
template<int N> class ObjectWrapper : public ObjectRoot {};
STRUCT(AssetViaTemplate) : public ObjectWrapper<1> {
    GENERATED_BODY()
};
STRUCT(ReflectedBase) : public NLS::Object {
    GENERATED_BODY()
    PROPERTY() int inheritedValue = 1;
};
template<class T> class DependentWrapper : public T {};
STRUCT(AssetViaDependentTemplate) : public DependentWrapper<NLS::Object> {
    GENERATED_BODY()
};
STRUCT(AssetViaReflectedTemplate) : public DependentWrapper<ReflectedBase> {
    GENERATED_BODY()
    PROPERTY() int ownValue = 2;
};
template<class T> class NestedWrapper : public DependentWrapper<T> {};
STRUCT(AssetViaNestedTemplate) : public NestedWrapper<NLS::Object> {
    GENERATED_BODY()
};
class ValueRoot {};
STRUCT(ValueViaDependentTemplate) : public DependentWrapper<ValueRoot> {
    GENERATED_BODY()
};
template<class T> class IgnoreObjectArgument : public DependentWrapper<ValueRoot> {};
STRUCT(ValueDespiteObjectArgument) : public IgnoreObjectArgument<NLS::Object> {
    GENERATED_BODY()
};
template<int N> class ValueWrapper {};
STRUCT(ValueViaTemplate) : public ValueWrapper<1> {
    GENERATED_BODY()
};
}
''')
        fixture.config["Headers"] = [str(header)]
        result, _ = fixture.run("serial", 1, "object-template")
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        generated = (fixture.output / "ObjectTemplate.generated.h").read_text(encoding="utf-8")
        self.assertIn('GetObjectTypeName(void) const override { return "NLS::Fixture::AssetViaTemplate"; }', generated)
        self.assertIn('GetObjectTypeName(void) const override { return "NLS::Fixture::AssetViaDependentTemplate"; }', generated)
        self.assertIn('GetObjectTypeName(void) const override { return "NLS::Fixture::AssetViaNestedTemplate"; }', generated)
        self.assertNotIn('GetObjectTypeName(void) const override { return "NLS::Fixture::ValueViaDependentTemplate"; }', generated)
        self.assertNotIn('GetObjectTypeName(void) const override { return "NLS::Fixture::ValueDespiteObjectArgument"; }', generated)
        self.assertNotIn('GetObjectTypeName(void) const override { return "NLS::Fixture::ValueViaTemplate"; }', generated)
        source = (fixture.output / "ObjectTemplate.generated.cpp").read_text(encoding="utf-8")
        start = source.index("void RegisterType_NLS__Fixture__AssetViaReflectedTemplate(")
        end = source.find("\nvoid RegisterType_", start + 1)
        registration = source[start:end if end >= 0 else None]
        self.assertIn('db.ResolveRegisteredType(moduleKey, "NLS::Fixture::ReflectedBase", reportMissingType)', registration)

    def test_parse_failure_preserves_existing_outputs(self):
        self.success(name="before-failure")
        before = self.fixture.snapshot()
        broken = self.fixture.root / "Runtime/Fixture/Broken.h"
        write_text(broken, '#include "Reflection/Macros.h"\nSTRUCT(Broken) { invalid C++ syntax; };\n')
        try:
            for mode in ("threads", "processes"):
                with self.subTest(mode=mode):
                    result, _ = self.fixture.run(mode, name=f"failure-{mode}", extra={
                        "Headers": [str(broken)] + self.fixture.headers,
                    })
                    self.assertNotEqual(result.returncode, 0)
                    self.assertIn("Broken.h", result.stdout + result.stderr)
                    self.assertEqual(before, self.fixture.snapshot())
        finally:
            broken.unlink()

    def test_header_edit_is_observed(self):
        header = Path(self.fixture.headers[0])
        original = header.read_text(encoding="utf-8")
        try:
            write_text(header, original.replace("value00", "editedValue"))
            self.success(name="edited-header")
            text = (self.fixture.output / "Item00.generated.cpp").read_text(encoding="utf-8")
            self.assertIn('"editedValue"', text)
            self.assertNotIn('"value00"', text)
        finally:
            write_text(header, original)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--parser", type=Path, required=True)
    parser.add_argument("--base-config", type=Path, required=True)
    parser.add_argument("--artifacts", type=Path, required=True)
    parser.add_argument("--benchmark-only", action="store_true")
    parser.add_argument("--baseline", action="store_true")
    args = parser.parse_args()
    fixture = ParserFixture(args.parser, args.base_config, args.artifacts)
    if not args.benchmark_only:
        ParallelParserTests.fixture = fixture
        suite = unittest.defaultTestLoader.loadTestsFromTestCase(ParallelParserTests)
        if not unittest.TextTestRunner(verbosity=2).run(suite).wasSuccessful():
            return 1
    timings = []
    modes = ("serial",) if args.baseline else ("serial", "threads", "processes")
    expected = None
    for mode in modes:
        result, elapsed = fixture.run(mode, 4, name=f"benchmark-{mode}")
        if result.returncode:
            raise RuntimeError(result.stdout + result.stderr)
        snapshot = fixture.snapshot()
        if expected is not None and snapshot != expected:
            raise AssertionError(f"{mode} output differs from serial")
        expected = snapshot
        digest = hashlib.sha256()
        for path, contents in sorted(snapshot.items()):
            digest.update(path.encode("utf-8"))
            digest.update(contents)
        timings.append(dict(mode=mode, seconds=round(elapsed, 3), files=len(snapshot), sha256=digest.hexdigest()))
    write_text(fixture.root / "timings.json", json.dumps(timings, indent=2))
    print(json.dumps(timings, indent=2))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
