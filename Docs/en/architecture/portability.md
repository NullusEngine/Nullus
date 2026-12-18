# Portable Standard Library

Nullus builds with three standard libraries: MSVC on Windows, libstdc++ on Linux, and libc++ on macOS. libc++ implements less of C++20 and C++23 than the other two, so code that compiles on Windows and Linux can still fail on macOS. The engine therefore does not call those facilities directly: each one has a replacement under `Runtime/Base`, and the engine uses only the replacement.

## Replacements

| Facility | Why it is unavailable | Engine replacement | Header |
| --- | --- | --- | --- |
| `std::atomic<std::shared_ptr<T>>` | libc++ has no specialisation for it | `NLS::Base::AtomicSharedPtr<T>` | `Runtime/Base/Threading/AtomicSharedPtr.h` |
| `std::jthread`, `std::stop_token` | libc++ ships them from LLVM 19 | `NLS::Base::JoinableThread`, `NLS::Base::JoinableThreadGroup` | `Runtime/Base/Jobs/JoinableThread.h` |
| `std::chrono::clock_cast` | libc++ has no implementation | `NLS::Base::FileTimeToDateTime`, `NLS::Base::FormatFileTime` | `Runtime/Base/Time/FileTime.h` |
| `std::from_chars` with a floating-point destination | libc++ has no floating-point overload | `NLS::Base::ParseFloatingPoint` | `Runtime/Base/Common/ParseFloatingPoint.h` |
| `std::to_chars` with a floating-point source | libc++ has no floating-point overload | `NLS::Base::FormatFloatingPoint`, `NLS::Base::FormatFloatingPointFixed` | `Runtime/Base/Common/ParseFloatingPoint.h` |
| `std::is_layout_compatible_v` | libc++ has no implementation | `static_assert` on `sizeof` and `offsetof` | — |
| `std::print`, `std::expected`, `std::mdspan`, `std::generator`, `std::stacktrace` | C++23, absent from libc++ | Not used; see the table entries above for the specific replacement | — |

## AtomicSharedPtr

`NLS::Base::AtomicSharedPtr<T>` holds a `std::shared_ptr<T>` behind a mutex. Only the pointer is synchronised, not the pointee.

```cpp
#include "Threading/AtomicSharedPtr.h"

class Renderer
{
    mutable NLS::Base::AtomicSharedPtr<const Statistics> m_published{std::make_shared<const Statistics>()};
};

void Renderer::Publish(std::shared_ptr<const Statistics> value)
{
    m_published.Store(std::move(value));
}

Statistics Renderer::GetStatistics() const
{
    return *m_published.Load();
}
```

| Member | Behaviour |
| --- | --- |
| `Load()` | Returns the current pointer, keeping the pointee alive for the caller |
| `Store(value)` | Replaces the pointer; the previous value is released after the lock is dropped |
| `Exchange(value)` | Replaces the pointer and returns the previous value |
| `CompareExchange(expected, desired)` | Swaps when the pointer still equals `expected`; on failure `expected` is updated |
| `IsNull()` | True when no pointer is stored |

Use it where a pointer is read and written from several threads a few times per frame. A lock-free design needs a different approach, not `std::atomic<std::shared_ptr<T>>`.

## JoinableThread

`NLS::Base::JoinableThread` owns one thread and joins it on destruction. `NLS::Base::JoinableThreadGroup` starts several and joins them all.

```cpp
#include "Jobs/JoinableThread.h"

NLS::Base::JoinableThread worker;
worker.Start([this] { Run(); });

NLS::Base::JoinableThreadGroup workers;
for (size_t i = 0; i < count; ++i)
    workers.Start([i] { Work(i); });
workers.JoinAll();
```

A worker that must be told to stop uses an explicit flag set under the mutex it waits on; see `Runtime/Core/Assets/SourceAssetScanner.cpp` for the shape.

## FileTime

`NLS::Base::FileTimeToDateTime` converts a `std::filesystem::file_time_type` to the engine's `NLS::Time::DateTime`. `FormatFileTime` renders it as local `YYYY-MM-DD HH:MM`.

```cpp
#include "Time/FileTime.h"

const auto written = std::filesystem::last_write_time(path);
const auto when = NLS::Base::FileTimeToDateTime(written);
label += NLS::Base::FormatFileTime(written);
```

The conversion samples both clock origins once per process and maps the file timestamp onto the Unix epoch, which is what `std::chrono::clock_cast` does internally.

## Floating-point text

`NLS::Base::ParseFloatingPoint` parses a complete string and rejects trailing characters, surrounding whitespace and non-finite results. `NLS::Base::FormatFloatingPoint` produces the shortest text that round-trips; `NLS::Base::FormatFloatingPointFixed` produces a fixed number of fractional digits.

```cpp
#include "Common/ParseFloatingPoint.h"

float parsed = 0.0f;
if (!NLS::Base::ParseFloatingPoint(text, parsed))
    return false;

const std::string shortest = NLS::Base::FormatFloatingPoint(parsed);
const std::string fixed4 = NLS::Base::FormatFloatingPointFixed(parsed, 4);
```

`FormatFloatingPointFixed` matches `std::to_chars` with `std::chars_format::fixed` byte for byte, which is why the animation hash and the layout ratios depend on it.

## Checking a change

`Tools/Verify/no_libcxx_gaps.py` scans `Runtime/`, `Project/` and `Tests/` for the facilities in the table above. The Checks workflow runs it on every push, so a change that reintroduces one of them fails before it reaches a build job.

```shell
python Tools/Verify/no_libcxx_gaps.py          # fail on any gap
python Tools/Verify/no_libcxx_gaps.py --list   # print the replacement table
```

The check resolves a floating-point `from_chars`/`to_chars` destination by its nearest declaration, so an `int32_t value` in the same file is not mistaken for a `double value`.

## Related pages

- [Module Structure](modules.md)
- [Jobs and Threading](jobs-threading.md)
