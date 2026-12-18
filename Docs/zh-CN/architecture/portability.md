# 跨平台标准库

Nullus 使用三种标准库构建：Windows 上的 MSVC、Linux 上的 libstdc++、macOS 上的 libc++。libc++ 对 C++20 和 C++23 的实现少于另外两者，因此在 Windows 和 Linux 上能编译的代码，到 macOS 上仍可能失败。引擎因此不直接调用这些设施：每一项在 `Runtime/Base` 下都有替代实现，引擎只使用替代实现。

## 替代对照

| 设施 | 不可用原因 | 引擎替代 | 头文件 |
| --- | --- | --- | --- |
| `std::atomic<std::shared_ptr<T>>` | libc++ 没有对应特化 | `NLS::Base::AtomicSharedPtr<T>` | `Runtime/Base/Threading/AtomicSharedPtr.h` |
| `std::jthread`、`std::stop_token` | libc++ 从 LLVM 19 才提供 | `NLS::Base::JoinableThread`、`NLS::Base::JoinableThreadGroup` | `Runtime/Base/Jobs/JoinableThread.h` |
| `std::chrono::clock_cast` | libc++ 没有实现 | `NLS::Base::FileTimeToDateTime`、`NLS::Base::FormatFileTime` | `Runtime/Base/Time/FileTime.h` |
| 目标为浮点的 `std::from_chars` | libc++ 没有浮点重载 | `NLS::Base::ParseFloatingPoint` | `Runtime/Base/Common/ParseFloatingPoint.h` |
| 源为浮点的 `std::to_chars` | libc++ 没有浮点重载 | `NLS::Base::FormatFloatingPoint`、`NLS::Base::FormatFloatingPointFixed` | `Runtime/Base/Common/ParseFloatingPoint.h` |
| `std::is_layout_compatible_v` | libc++ 没有实现 | 对 `sizeof` 和 `offsetof` 的 `static_assert` | — |
| `std::print`、`std::expected`、`std::mdspan`、`std::generator`、`std::stacktrace` | 属于 C++23，libc++ 未提供 | 不使用；具体替代见上表对应项 | — |

## AtomicSharedPtr

`NLS::Base::AtomicSharedPtr<T>` 在互斥量后持有一个 `std::shared_ptr<T>`。只有指针本身受同步保护，所指对象不受保护。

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

| 成员 | 行为 |
| --- | --- |
| `Load()` | 返回当前指针，并让所指对象在调用方使用期间保持存活 |
| `Store(value)` | 替换指针；旧值在释放锁之后才销毁 |
| `Exchange(value)` | 替换指针并返回旧值 |
| `CompareExchange(expected, desired)` | 指针仍等于 `expected` 时交换；失败时把 `expected` 更新为当前值 |
| `IsNull()` | 未持有指针时为真 |

适用于每帧数次、跨线程读写指针的场景。需要无锁设计时应改用其他方案，而不是 `std::atomic<std::shared_ptr<T>>`。

## JoinableThread

`NLS::Base::JoinableThread` 持有一个线程并在析构时汇合。`NLS::Base::JoinableThreadGroup` 启动多个并全部汇合。

```cpp
#include "Jobs/JoinableThread.h"

NLS::Base::JoinableThread worker;
worker.Start([this] { Run(); });

NLS::Base::JoinableThreadGroup workers;
for (size_t i = 0; i < count; ++i)
    workers.Start([i] { Work(i); });
workers.JoinAll();
```

需要通知工作线程退出时，使用在它等待的互斥量保护下设置的显式标志；`Runtime/Core/Assets/SourceAssetScanner.cpp` 展示了这种写法。

## FileTime

`NLS::Base::FileTimeToDateTime` 把 `std::filesystem::file_time_type` 转换为引擎的 `NLS::Time::DateTime`。`FormatFileTime` 按本地时间输出 `YYYY-MM-DD HH:MM`。

```cpp
#include "Time/FileTime.h"

const auto written = std::filesystem::last_write_time(path);
const auto when = NLS::Base::FileTimeToDateTime(written);
label += NLS::Base::FormatFileTime(written);
```

转换在每个进程中采样一次两个时钟的起点，把文件时间戳映射到 Unix 纪元，这正是 `std::chrono::clock_cast` 内部的做法。

## 浮点文本

`NLS::Base::ParseFloatingPoint` 解析完整字符串，拒绝尾随字符、首尾空白和非有限结果。`NLS::Base::FormatFloatingPoint` 生成可精确往返的最短文本；`NLS::Base::FormatFloatingPointFixed` 生成固定小数位数。

```cpp
#include "Common/ParseFloatingPoint.h"

float parsed = 0.0f;
if (!NLS::Base::ParseFloatingPoint(text, parsed))
    return false;

const std::string shortest = NLS::Base::FormatFloatingPoint(parsed);
const std::string fixed4 = NLS::Base::FormatFloatingPointFixed(parsed, 4);
```

`FormatFloatingPointFixed` 与 `std::to_chars` 的 `std::chars_format::fixed` 逐字节一致，动画哈希和布局比例因此依赖它。

## 检查改动

`Tools/Verify/no_libcxx_gaps.py` 扫描 `Runtime/`、`Project/` 和 `Tests/` 中上表所列的设施。Checks 工作流在每次推送时运行它，因此重新引入这些设施的改动会在进入构建任务之前失败。

```shell
python Tools/Verify/no_libcxx_gaps.py          # 发现缺口即失败
python Tools/Verify/no_libcxx_gaps.py --list   # 打印替代对照
```

检查按最近的声明判定浮点 `from_chars`/`to_chars` 的目标类型，同一文件里的 `int32_t value` 不会被误判为 `double value`。

## 相关页面

- [模块结构](modules.md)
- [任务系统与线程模型](jobs-threading.md)
