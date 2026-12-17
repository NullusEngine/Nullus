#include "Panels/Console.h"
#include "Panels/EditorPanelPrimitives.h"
#include "Panels/ConsoleSourceLocation.h"

#include <Debug/StackTrace.h>
#include <Scripting/ScriptErrorConsole.h>
#include <UI/Controls/Button.h>
#include <UI/Controls/Label.h>
#include <UI/Controls/TextField.h>
#include <UI/Controls/StatusBarContent.h>
#include <UI/Core/IdentityScope.h>
#include <UI/Text/TextLayoutEngine.h>

#include <algorithm>
#include <cmath>
#include <ctime>
#include <utility>

using namespace NLS;
using namespace NLS::Editor;
using namespace NLS::Debug;

namespace
{
ELogLevel ToLogLevel(Scripting::ScriptErrorSeverity severity)
{
    switch (severity)
    {
    case Scripting::ScriptErrorSeverity::Info: return ELogLevel::LOG_INFO;
    case Scripting::ScriptErrorSeverity::Warning: return ELogLevel::LOG_WARNING;
    case Scripting::ScriptErrorSeverity::Error:
    case Scripting::ScriptErrorSeverity::Fatal: return ELogLevel::LOG_ERROR;
    }
    return ELogLevel::LOG_ERROR;
}

ConsoleEntrySource ToSource(Scripting::ScriptLanguage language)
{
    if (language == Scripting::ScriptLanguage::CSharp) return ConsoleEntrySource::CSharp;
    if (language == Scripting::ScriptLanguage::Lua) return ConsoleEntrySource::Lua;
    return ConsoleEntrySource::Build;
}

ConsoleEntrySource ToSource(ELogSource source)
{
    switch (source)
    {
    case ELogSource::CSharp: return ConsoleEntrySource::CSharp;
    case ELogSource::Lua: return ConsoleEntrySource::Lua;
    case ELogSource::Build: return ConsoleEntrySource::Build;
    case ELogSource::General: return ConsoleEntrySource::General;
    }
    return ConsoleEntrySource::General;
}

void ApplyStackOptions(const ConsoleOptions& options)
{
    Logger::SetStackTraceMode(ELogLevel::LOG_DEFAULT, static_cast<StackTraceMode>(options.messageStack));
    Logger::SetStackTraceMode(ELogLevel::LOG_WARNING, static_cast<StackTraceMode>(options.warningStack));
    Logger::SetStackTraceMode(ELogLevel::LOG_ERROR, static_cast<StackTraceMode>(options.errorStack));
}

const char* SourceName(ConsoleEntrySource source)
{
    switch (source)
    {
    case ConsoleEntrySource::CSharp: return "C#";
    case ConsoleEntrySource::Lua: return "Lua";
    case ConsoleEntrySource::Build: return "Build";
    case ConsoleEntrySource::General: return "Editor";
    }
    return "Editor";
}

std::string ClockText(const std::string& date)
{
    const auto separator = date.find('_');
    if (separator == std::string::npos) return date;
    auto result = date.substr(separator + 1);
    std::replace(result.begin(), result.end(), '-', ':');
    return result;
}

std::string CurrentClock()
{
    const auto now = std::time(nullptr);
    std::tm local{};
#if defined(_WIN32)
    localtime_s(&local, &now);
#else
    localtime_r(&now, &local);
#endif
    char buffer[16]{};
    std::strftime(buffer, sizeof(buffer), "%H:%M:%S", &local);
    return buffer;
}

std::string ScriptMessage(const Scripting::ScriptError& error)
{
    std::string location = error.sourcePath;
    if (error.line > 0) location += ":" + std::to_string(error.line);
    if (error.column > 0) location += ":" + std::to_string(error.column);
    return "[" + std::string(SourceName(ToSource(error.language))) + "] " +
        (location.empty() ? error.message : location + " - " + error.message);
}

std::string EntryText(const ConsoleLogEntry& entry, bool timestamp)
{
    return (timestamp && !entry.timestamp.empty() ? "[" + entry.timestamp + "]  " : "") + entry.message;
}

std::string FullText(const ConsoleLogEntry& entry)
{
    std::string result = EntryText(entry, true);
    if (!entry.sourcePath.empty())
    {
        result += "\n" + entry.sourcePath;
        if (entry.line > 0) result += ":" + std::to_string(entry.line);
        if (entry.column > 0) result += ":" + std::to_string(entry.column);
    }
    if (!entry.stackTrace.empty()) result += "\n" + entry.stackTrace;
    return result;
}

constexpr float gap = 4.0f;
constexpr float buttonHeight = 24.0f;

void Place(UI::UIElement& element, float x, float y, float width, float height,
    UI::UILayoutMode mode = UI::UILayoutMode::Absolute)
{
    UI::UILayoutParams layout;
    layout.mode = mode;
    layout.offsetMin = {x, y};
    layout.size = {(std::max)(0.0f, width), (std::max)(0.0f, height)};
    layout.clipChildren = true;
    element.SetLayout(layout);
}

UI::Button& Button(UI::UIElement& parent, std::string id, std::string text,
    float x, float y, float width, float height, std::function<void()> action)
{
    auto button = std::make_unique<UI::Button>(id);
    button->SetText(std::move(text));
    button->SetEnabled(static_cast<bool>(action));
    ApplyPanelControl(*button);
    if (action) button->AddEventListener(UI::UIEventType::Click, [action = std::move(action)](UI::UIEvent& event) {
        action();
        event.StopPropagation();
    });
    Place(*button, x, y, width, height);
    auto& result = *button;
    parent.AddChild(std::move(button));
    return result;
}

void Label(UI::UIElement& parent, std::string id, std::string text, float x, float y, float width, float height)
{
    auto label = std::make_unique<UI::Label>(std::move(id));
    label->SetText(std::move(text));
    Place(*label, x, y, width, height);
    parent.AddChild(std::move(label));
}

std::unique_ptr<UI::UIElement> Region(const char* id, float x, float y, float width, float height)
{
    auto region = std::make_unique<UI::UIElement>(UI::UIElementType::Panel, id);
    Place(*region, x, y, width, height, UI::UILayoutMode::Scroll);
    region->SetInteractive(true);
    ApplyPanelSurface(*region);
    return region;
}
}

Console::Console(const std::string& title, bool opened)
    : UI::Panel({.name = title, .identity = "console", .dock = UI::EPanelDock::Bottom, .opened = opened, .dockWith = "asset-browser"})
{
    SetOptions(m_options);
    m_logListener = Logger::LogEvent += [this](const LogData& data) { OnLogIntercepted(data); };
}

void Console::PrepareContent()
{
    ObserveContent(m_model.Revision(), m_model.DroppedCount(), m_options, m_search, m_selectedId);
    ObserveContent(m_menuRowId, m_menuAnchor, m_openOptions);
}

Console::~Console()
{
    Logger::LogEvent -= m_logListener;
}

void Console::OnLogIntercepted(const LogData& data)
{
    std::lock_guard lock(m_pendingLogsMutex);
    if (m_pendingLogs.size() >= 10000)
    {
        m_pendingDroppedError |= m_pendingLogs.front().data.logLevel == ELogLevel::LOG_ERROR;
        m_pendingLogs.pop_front();
        ++m_pendingDropped;
    }
    m_pendingLogs.push_back({data, std::chrono::steady_clock::now()});
}

void Console::FlushPendingLogs()
{
    std::deque<PendingLog> pending;
    uint64_t dropped = 0;
    bool droppedError = false;
    {
        std::lock_guard lock(m_pendingLogsMutex);
        pending.swap(m_pendingLogs);
        dropped = std::exchange(m_pendingDropped, 0);
        droppedError = std::exchange(m_pendingDroppedError, false);
    }
    m_model.RecordDropped(dropped);
    if (droppedError && m_options.errorPause) m_errorPauseRequested = true;
    for (const auto& log : pending) AddLog(log.data, log.received);
}

void Console::UpdateStatus(ELogLevel level, const std::string& message,
    std::chrono::steady_clock::time_point received)
{
    if (m_options.errorPause && level == ELogLevel::LOG_ERROR) m_errorPauseRequested = true;
    const auto sequence = ++m_nextConsoleSequence;
    if (received >= m_lastStatusReceipt)
    {
        m_lastStatusReceipt = received;
        m_statusSnapshot = {true, level, message, sequence};
    }
}

void Console::AddLog(const LogData& data, std::chrono::steady_clock::time_point received)
{
    UpdateStatus(data.logLevel, data.message, received);
    ConsoleLogEntry entry;
    entry.received = received;
    entry.level = data.logLevel;
    entry.source = ToSource(data.source);
    entry.timestamp = ClockText(data.date);
    entry.message = data.message;
    entry.sourcePath = data.sourceFile;
    entry.line = data.sourceLine;
    entry.scriptStack = data.scriptStack;
    entry.stackTrace = data.scriptStack;
    if (data.nativeStack)
    {
        entry.nativeFrames = data.nativeStack->frames;
        if (!entry.stackTrace.empty()) entry.stackTrace += '\n';
        entry.stackTrace += StackTrace::RawText(entry.nativeFrames);
    }
    const auto id = m_model.Add(std::move(entry));
    if (data.nativeStack) m_pendingNativeResolutions.push_back({id, data.nativeStack});
}

void Console::UpdateLogState(const Scripting::ScriptErrorConsole* scriptConsole)
{
    FlushPendingLogs();
    if (!scriptConsole) scriptConsole = m_scriptConsole;
    if (scriptConsole) FlushScriptDiagnostics(*scriptConsole);
    std::erase_if(m_pendingNativeResolutions, [this](const PendingNativeResolution& pending)
    {
        if (!pending.trace->ready.load(std::memory_order_acquire)) return false;
        std::lock_guard lock(pending.trace->mutex);
        m_model.SetResolvedStack(pending.entryId, pending.trace->resolved);
        return true;
    });
    if (m_selectedId && !m_model.Find(m_selectedId)) m_selectedId = 0;
}

void Console::SetScriptConsole(Scripting::ScriptErrorConsole* scriptConsole,
    std::function<void(const Scripting::ScriptError&)> openDiagnostic)
{
    if (m_scriptConsole != scriptConsole) m_forwardedScriptSequence = 0;
    m_scriptConsole = scriptConsole;
    m_openDiagnostic = std::move(openDiagnostic);
}

void Console::FlushScriptDiagnostics(const Scripting::ScriptErrorConsole& scriptConsole)
{
    const auto& errors = scriptConsole.GetErrors();
    const auto next = scriptConsole.GetNextSequence();
    const auto first = next - errors.size();
    auto sequence = std::max(m_forwardedScriptSequence, first);
    for (; sequence < next; ++sequence)
        AddScriptDiagnostic(errors[static_cast<size_t>(sequence - first)], scriptConsole.GetReceiptTime(sequence));
    m_forwardedScriptSequence = next;
}

void Console::AddScriptDiagnostic(const Scripting::ScriptError& error)
{
    AddScriptDiagnostic(error, std::chrono::steady_clock::now());
}

void Console::AddScriptDiagnostic(const Scripting::ScriptError& error, std::chrono::steady_clock::time_point received)
{
    const auto message = ScriptMessage(error);
    const auto level = ToLogLevel(error.severity);
    UpdateStatus(level, "[Script] " + message, received);
    ConsoleLogEntry entry;
    entry.received = received;
    entry.level = level;
    entry.source = ToSource(error.language);
    entry.timestamp = error.logDate.empty() ? CurrentClock() : ClockText(error.logDate);
    entry.message = "[Script] " + message;
    entry.stackTrace = entry.scriptStack = error.stackTrace;
    if (error.nativeStack)
    {
        entry.nativeFrames = error.nativeStack->frames;
        if (!entry.stackTrace.empty()) entry.stackTrace += '\n';
        entry.stackTrace += StackTrace::RawText(entry.nativeFrames);
    }
    entry.sourcePath = error.sourcePath;
    entry.line = error.line;
    entry.column = error.column;
    entry.diagnostic = error;
    const auto id = m_model.Add(std::move(entry));
    if (error.nativeStack) m_pendingNativeResolutions.push_back({id, error.nativeStack});
}

void Console::SetOptions(const ConsoleOptions& options)
{
    m_options = options;
    m_options.lineCount = std::clamp(m_options.lineCount, 1, 10);
    m_options.detailRatio = std::clamp(m_options.detailRatio, .15f, .75f);
    m_options.messageStack = std::clamp(m_options.messageStack, 0, 2);
    m_options.warningStack = std::clamp(m_options.warningStack, 0, 2);
    m_options.errorStack = std::clamp(m_options.errorStack, 0, 2);
    if (!m_options.errorPause) m_errorPauseRequested = false;
    ApplyStackOptions(m_options);
    FilterLogs();
}

void Console::OptionsChanged()
{
    ApplyStackOptions(m_options);
    FilterLogs();
    if (m_optionsChanged) m_optionsChanged(m_options);
}

void Console::ClearOnPlay() { if (m_options.clearOnPlay) Clear(); }
void Console::ClearOnBuild() { if (m_options.clearOnBuild) Clear(); }
void Console::ClearOnRecompile() { if (m_options.clearOnRecompile) Clear(); }

void Console::Clear()
{
    {
        std::lock_guard lock(m_pendingLogsMutex);
        m_pendingLogs.clear();
        m_pendingDropped = 0;
        m_pendingDroppedError = false;
    }
    m_model.Clear();
    m_pendingNativeResolutions.clear();
    if (m_scriptConsole)
    {
        m_scriptConsole->Clear();
        m_forwardedScriptSequence = m_scriptConsole->GetNextSequence();
    }
    if (m_selectedId && !m_model.Find(m_selectedId)) m_selectedId = 0;
    m_errorPauseRequested = false;
    m_statusSnapshot = {};
    m_lastStatusReceipt = {};
    m_followBottom = true;
    m_listScroll = 0;
    m_menuRowId = 0;
    m_rowsDirty = true;
}

void Console::ReplaceCompilerDiagnostics(std::vector<ConsoleLogEntry> diagnostics)
{
    for (auto& diagnostic : diagnostics)
    {
        if (diagnostic.timestamp.empty()) diagnostic.timestamp = CurrentClock();
    }
    m_model.ReplaceCompilerDiagnostics(std::move(diagnostics));
    if (m_selectedId && !m_model.Find(m_selectedId)) m_selectedId = 0;
    m_rowsDirty = true;
}

void Console::FilterLogs()
{
    m_filter.messages = m_options.messages;
    m_filter.warnings = m_options.warnings;
    m_filter.errors = m_options.errors;
    m_filter.csharp = m_options.csharp;
    m_filter.lua = m_options.lua;
    m_filter.build = m_options.build;
    m_filter.collapse = m_options.collapse;
    m_filter.search = m_search;
    m_rowsDirty = true;
    MarkContentDirty();
}

bool Console::IsAllowedByFilter(ELogLevel level)
{
    switch (level)
    {
    case ELogLevel::LOG_DEFAULT:
    case ELogLevel::LOG_INFO: return m_options.messages;
    case ELogLevel::LOG_WARNING: return m_options.warnings;
    case ELogLevel::LOG_ERROR: return m_options.errors;
    }
    return false;
}

void Console::RefreshRows()
{
    if (!m_rowsDirty && m_rowsRevision == m_model.Revision()) return;
    m_rows = m_model.BuildRows(m_filter, m_selectedId);
    m_rowsRevision = m_model.Revision();
    m_rowsDirty = false;
}

bool Console::ExecuteCommand(const std::string& id)
{
    if (id == "end")
    {
        ScrollToBottom();
        return true;
    }
    RefreshRows();
    if (id == "previous" || id == "next")
    {
        if (m_rows.empty()) return false;
        int selected = -1;
        for (size_t i = 0; i < m_rows.size(); ++i) if (m_rows[i].containsSelection) { selected = static_cast<int>(i); break; }
        selected = std::clamp(selected < 0 ? 0 : selected + (id == "previous" ? -1 : 1), 0, static_cast<int>(m_rows.size()) - 1);
        m_selectedId = m_rows[static_cast<size_t>(selected)].entry->id;
        m_rowsDirty = true;
        m_scrollToSelection = true;
        m_followBottom = false;
        MarkContentDirty();
        return true;
    }
    const auto* entry = m_model.Find(m_selectedId);
    if (!entry) return false;
    if (id == "open") { OpenEntry(*entry); return true; }
    if (id == "copy") return m_writeClipboard && m_writeClipboard(FullText(*entry));
    return false;
}

void Console::OpenSource(const std::string& path, int line, int column)
{
    if (!m_openDiagnostic || !CanOpenSource(path)) return;
    Scripting::ScriptError error;
    error.sourcePath = path;
    error.line = line;
    error.column = column;
    m_openDiagnostic(error);
}

bool Console::CanOpenSource(const std::string& path) const
{
    return !path.empty() && (!m_sourceAvailable || m_sourceAvailable(path));
}

void Console::OpenEntry(const ConsoleLogEntry& entry)
{
    if (entry.diagnostic && m_openDiagnostic && CanOpenSource(entry.diagnostic->sourcePath))
    {
        m_openDiagnostic(*entry.diagnostic);
        return;
    }
    if (CanOpenSource(entry.sourcePath)) { OpenSource(entry.sourcePath, entry.line, entry.column); return; }
    size_t start = 0;
    while (start < entry.stackTrace.size())
    {
        const auto end = entry.stackTrace.find('\n', start);
        const auto location = ParseConsoleStackLocation(entry.stackTrace.substr(start, end - start));
        if (CanOpenSource(location.path)) { OpenSource(location.path, location.line, 0); return; }
        if (end == std::string::npos) break;
        start = end + 1;
    }
}

std::unique_ptr<UI::UIElement> Console::BuildContent(float width, float height)
{
    RefreshRows();
    m_firstVisibleRow = 0;
    m_menuEntryCount = 0;
    if (!m_model.Find(m_menuRowId)) m_menuRowId = 0;

    UI::IdentityScopeGuard panelIdentity(GetContentIdentity());
    auto root = std::make_unique<UI::UIElement>(UI::UIElementType::Panel, "console-root");
    Place(*root, 0, 0, width, height);
    ApplyPanelSurface(*root);
    root->AddEventListener(UI::UIEventType::Click, [this](UI::UIEvent&) { m_menuRowId = 0; });
    float x = gap;
    float y = gap;
    const auto next = [&](float requested) {
        const float extent = (std::min)(requested, (std::max)(1.0f, width - gap * 2));
        if (x > gap && x + extent > width - gap) { x = gap; y += buttonHeight + gap; }
        const Maths::Rect rect{x, y, extent, buttonHeight};
        x += extent + gap;
        return rect;
    };
    auto tool = [&](const std::string& id, std::string text, float size, std::function<void()> action) {
        const auto rect = next(size);
        Button(*root, id, std::move(text), rect.x, rect.y, rect.width, rect.height, std::move(action));
    };
    const auto counts = m_model.Counts();
    tool("clear", "Clear", 55, [this] { Clear(); });
    tool("options", m_openOptions ? "Logs" : "Options", 85, [this] { m_openOptions = !m_openOptions; m_menuRowId = 0; });
    auto toggle = [&](const char* id, std::string label, bool ConsoleOptions::* value, float size) {
        const auto rect = next(size);
        auto& toggleButton = Button(*root, id, std::move(label), rect.x, rect.y, rect.width, rect.height, [this, value] {
            m_options.*value = !(m_options.*value);
            if (!m_options.errorPause) m_errorPauseRequested = false;
            OptionsChanged();
        });
        toggleButton.SetSelected(m_options.*value);
    };
    toggle("messages", "Messages " + std::to_string(counts.messages), &ConsoleOptions::messages, 115);
    toggle("warnings", "Warnings " + std::to_string(counts.warnings), &ConsoleOptions::warnings, 115);
    toggle("errors", "Errors " + std::to_string(counts.errors), &ConsoleOptions::errors, 100);
    const auto searchRect = next(220);
    auto search = std::make_unique<UI::TextField>("search");
    UI::TextFieldOptions searchOptions;
    searchOptions.placeholder = "Search logs";
    searchOptions.commitMode = UI::ETextFieldCommitMode::Continuous;
    searchOptions.filter.maxLengthBytes = 511;
    search->Synchronize(m_search, searchOptions);
    ApplyPanelSearchField(*search);
    search->AddEventListener(UI::UIEventType::ValueChanged, [this](UI::UIEvent& event) {
        m_search = static_cast<const UI::TextField&>(*event.target).GetEditBuffer();
        m_listScroll = 0;
        m_followBottom = false;
        FilterLogs();
    });
    Place(*search, searchRect.x, searchRect.y, searchRect.width, searchRect.height);
    root->AddChild(std::move(search));
    y += buttonHeight + gap;
    x = gap;
    if (m_openOptions)
    {
        toggle("collapse", "Collapse", &ConsoleOptions::collapse, 106);
        toggle("error-pause", "Error pause", &ConsoleOptions::errorPause, 120);
        toggle("timestamp", "Timestamps", &ConsoleOptions::showTimestamp, 124);
        toggle("clear-play", "Clear on Play", &ConsoleOptions::clearOnPlay, 140);
        toggle("clear-build", "Clear on Build", &ConsoleOptions::clearOnBuild, 140);
        toggle("clear-compile", "Clear on Recompile", &ConsoleOptions::clearOnRecompile, 170);
        toggle("csharp", "C#", &ConsoleOptions::csharp, 55);
        toggle("lua", "Lua", &ConsoleOptions::lua, 55);
        toggle("build", "Build", &ConsoleOptions::build, 62);
        tool("lines", "Entry lines: " + std::to_string(m_options.lineCount), 120, [this] {
            m_options.lineCount = m_options.lineCount == 10 ? 1 : m_options.lineCount + 1;
            OptionsChanged();
        });
        const auto stackMode = [&](const char* id, std::string label, int ConsoleOptions::* mode) {
            constexpr const char* values[] = {"None", "Script", "Full"};
            tool(id, std::move(label) + values[m_options.*mode], 176, [this, mode] {
                m_options.*mode = (m_options.*mode + 1) % 3;
                OptionsChanged();
            });
        };
        stackMode("message-stack", "Message stack: ", &ConsoleOptions::messageStack);
        stackMode("warning-stack", "Warning stack: ", &ConsoleOptions::warningStack);
        stackMode("error-stack", "Error stack: ", &ConsoleOptions::errorStack);
        tool("open-log", "Open Editor Log", 145, m_openLogFile);
        y += buttonHeight + gap;
    }
    if (m_model.DroppedCount())
    {
        Label(*root, "dropped", std::to_string(m_model.DroppedCount()) + " older messages discarded", gap, y, width - 2 * gap, 18);
        y += 20;
    }
    constexpr float divider = 5.0f;
    const float available = height - y - divider;
    if (available <= 0.0f) return root;
    const float detailHeight = available * m_options.detailRatio;
    const float listHeight = available - detailHeight;
    const float rowHeight = 18.0f * m_options.lineCount + gap;
    const float listLimit = (std::max)(0.0f, m_rows.size() * rowHeight - listHeight);
    if (m_followBottom) m_listScroll = listLimit;
    if (m_scrollToSelection)
    {
        const auto selected = std::find_if(m_rows.begin(), m_rows.end(), [](const auto& row) { return row.containsSelection; });
        if (selected != m_rows.end())
            m_listScroll = static_cast<float>(selected - m_rows.begin()) * rowHeight - listHeight * 0.5f;
        m_scrollToSelection = false;
    }
    m_listScroll = (std::clamp)(m_listScroll, 0.0f, listLimit);
    auto list = Region("log-list", 0, y, width, listHeight);
    list->AddEventListener(UI::UIEventType::Scroll, [this, rowHeight, listLimit](UI::UIEvent& event) {
        m_listScroll = (std::clamp)(m_listScroll + event.wheel * rowHeight, 0.0f, listLimit);
        m_followBottom = m_listScroll >= listLimit;
        m_menuRowId = 0;
        MarkContentDirty();
        event.StopPropagation();
    });
    if (m_rows.empty())
        AddPanelMessage(*list, "empty", m_model.Entries().empty() ? "No messages." : "No matching messages.", gap, gap, width - 2 * gap);
    const size_t first = (std::min)(m_rows.size(), static_cast<size_t>(m_listScroll / rowHeight));
    const size_t end = (std::min)(m_rows.size(), first + static_cast<size_t>(std::ceil(listHeight / rowHeight)) + 1);
    for (size_t i = first; i < end; ++i)
    {
        const auto& row = m_rows[i];
        const auto& entry = *row.entry;
        const auto id = entry.id;
        const float rowY = i * rowHeight - m_listScroll;
        const auto key = "log/" + std::to_string(id);
        auto& rowButton = Button(*list, key, "", 0, rowY, width, rowHeight - 1, [this, id] {
            const auto now = std::chrono::steady_clock::now();
            if (m_lastRowClicked == id && now - m_lastRowClickTime < std::chrono::milliseconds(400))
                if (const auto* current = m_model.Find(id)) OpenEntry(*current);
            m_lastRowClickTime = now;
            m_lastRowClicked = id;
            if (m_selectedId != id) m_detailScroll = 0;
            m_selectedId = id;
            m_rowsDirty = true;
            m_menuRowId = 0;
            MarkContentDirty();
        });
        rowButton.SetSelected(row.containsSelection);
        ApplyPanelControl(rowButton, row.containsSelection);
        rowButton.AddEventListener(UI::UIEventType::ContextMenu, [this, id](UI::UIEvent& event) {
            OpenRowMenu(id, event.position);
            event.StopPropagation();
        });
        auto label = std::make_unique<UI::Label>("message");
        std::string text = EntryText(entry, m_options.showTimestamp);
        if (row.count > 1) text = "(" + std::to_string(row.count) + ") " + text;
        label->SetText(std::move(text));
        auto style = label->GetStyle();
        if (entry.level == ELogLevel::LOG_ERROR) style.color = {1.0f, 0.50f, 0.42f, 1.0f};
        if (entry.level == ELogLevel::LOG_WARNING) style.color = {1.0f, 0.79f, 0.30f, 1.0f};
        label->SetStyle(style);
        Place(*label, gap, 1, width - 2 * gap, rowHeight - 2);
        rowButton.AddChild(std::move(label));
        if (!m_firstVisibleRow)
        {
            m_firstVisibleRow = id;
            m_firstVisibleRowCentre = {width * 0.5f, y + ((std::max)(0.0f, rowY) + (std::min)(listHeight, rowY + rowHeight)) * 0.5f};
        }
    }
    root->AddChild(std::move(list));

    auto& splitter = AddPanelSplitter(*root, "detail-splitter", 0, y + listHeight, width, divider);
    splitter.AddEventListener(UI::UIEventType::PointerDown, [this](UI::UIEvent& event) {
        m_draggingSplitter = true;
        event.requestPointerCapture = true;
    });
    splitter.AddEventListener(UI::UIEventType::PointerMove, [this, y, available](UI::UIEvent& event) {
        if (m_draggingSplitter)
            m_options.detailRatio = (std::clamp)(1.0f - (event.position.y - y) / available, 0.15f, 0.75f);
    });
    const auto finishSplit = [this](UI::UIEvent&) {
        if (!std::exchange(m_draggingSplitter, false)) return;
        OptionsChanged();
    };
    splitter.AddEventListener(UI::UIEventType::PointerUp, finishSplit);
    splitter.AddEventListener(UI::UIEventType::PointerCancel, finishSplit);

    auto details = Region("log-details", 0, y + listHeight + divider, width, detailHeight);
    if (const auto* entry = m_model.Find(m_selectedId))
    {
        details->AddEventListener(UI::UIEventType::ContextMenu, [this, id = entry->id](UI::UIEvent& event) {
            OpenRowMenu(id, event.position);
            event.StopPropagation();
        });
        float detailY = gap;
        const auto addDetail = [&](const std::string& id, const std::string& text, float h) {
            Label(*details, id, text, gap, detailY, width - 2 * gap, h);
            detailY += h + gap;
        };
        addDetail("source-time", std::string(SourceName(entry->source)) + " " + entry->timestamp, 20);
        const auto messageSize = UI::TextLayoutEngine().Layout(entry->message, width - 2 * gap);
        addDetail("description", entry->message, (std::max)(20.0f, messageSize.height));
        if (!entry->sourcePath.empty())
        {
            const auto id = entry->id;
            Button(*details, "source", entry->sourcePath + ":" + std::to_string(entry->line), gap, detailY,
                width - 2 * gap, buttonHeight, [this, id] { if (const auto* current = m_model.Find(id)) OpenEntry(*current); });
            detailY += buttonHeight + gap;
        }
        for (size_t start = 0; start < entry->stackTrace.size();)
        {
            const auto finish = entry->stackTrace.find('\n', start);
            const auto line = entry->stackTrace.substr(start, finish - start);
            const auto location = ParseConsoleStackLocation(line);
            const auto id = "stack/" + std::to_string(start);
            if (CanOpenSource(location.path))
            {
                Button(*details, id, line, gap, detailY, width - 2 * gap, buttonHeight,
                    [this, location] { OpenSource(location.path, location.line, 0); });
                detailY += buttonHeight + gap;
            }
            else addDetail(id, line, 18);
            if (finish == std::string::npos) break;
            start = finish + 1;
        }
        const float detailLimit = (std::max)(0.0f, detailY - detailHeight);
        m_detailScroll = (std::clamp)(m_detailScroll, 0.0f, detailLimit);
        details->SetScrollOffset({0, m_detailScroll});
        details->AddEventListener(UI::UIEventType::Scroll, [this, detailLimit](UI::UIEvent& event) {
            m_detailScroll = (std::clamp)(m_detailScroll + event.wheel * 22, 0.0f, detailLimit);
            event.currentTarget->SetScrollOffset({0, m_detailScroll});
            event.StopPropagation();
        });
    }
    else AddPanelMessage(*details, "no-selection", "Select a message to see details.", gap, gap, width - 2 * gap);
    root->AddChild(std::move(details));

    if (const auto* entry = m_model.Find(m_menuRowId))
    {
        const float menuWidth = (std::min)(168.0f, width);
        const float menuHeight = 3 * buttonHeight;
        const float menuX = (std::clamp)(m_menuAnchor.x, 0.0f, (std::max)(0.0f, width - menuWidth));
        const float menuY = (std::clamp)(m_menuAnchor.y, 0.0f, (std::max)(0.0f, height - menuHeight));
        const auto id = entry->id;
        auto copy = [this, id](bool full) {
            if (const auto* current = m_model.Find(id); current && m_writeClipboard)
                m_writeClipboard(full ? FullText(*current) : current->message);
            m_menuRowId = 0;
        };
        Button(*root, "copy-message", "Copy Message", menuX, menuY, menuWidth, buttonHeight, [copy] { copy(false); });
        Button(*root, "copy-record", "Copy Full Record", menuX, menuY + buttonHeight, menuWidth, buttonHeight, [copy] { copy(true); });
        std::function<void()> open;
        if (CanOpenSource(entry->sourcePath)) open = [this, id] {
            if (const auto* current = m_model.Find(id)) OpenEntry(*current);
            m_menuRowId = 0;
        };
        Button(*root, "open-source", "Open Source", menuX, menuY + 2 * buttonHeight, menuWidth, buttonHeight, std::move(open));
        m_menuEntryCount = 3;
    }
    return root;
}

void Console::OpenRowMenu(uint64_t id, Maths::Vector2 position)
{
    if (!m_model.Find(id)) return;
    m_menuRowId = id;
    m_menuAnchor = position;
    m_selectedId = id;
    m_detailScroll = 0;
    m_rowsDirty = true;
}

bool Console::TryGetFirstRowCentre(Maths::Vector2& out) const
{
    if (!IsOpened() || !m_firstVisibleRow) return false;
    out = {GetRect().x + m_firstVisibleRowCentre.x, GetRect().y + m_firstVisibleRowCentre.y};
    return true;
}

bool Console::SelfTestOpenFirstRowMenu()
{
    if (!IsOpened() || !m_model.Find(m_firstVisibleRow)) return false;
    OpenRowMenu(m_firstVisibleRow, m_firstVisibleRowCentre);
    return true;
}
