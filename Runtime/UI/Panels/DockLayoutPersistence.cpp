#include "UI/Panels/DockLayoutPersistence.h"
#include "Core/Filesystem/FileSystem.h"
#include "Core/Filesystem/FileSystemQuery.h"

#include <algorithm>
#include <cerrno>
#include <cstdlib>
#include <system_error>
#include <charconv>
#include <filesystem>
#include <fstream>
#include <sstream>

namespace NLS::UI
{
namespace
{
    constexpr char kFieldSeparator = '\t';
    constexpr char kLineSeparator = '\n';

    // What a dock is called in the file. Names rather than numbers: a layout file a user might hand-edit should
    // not require them to know that 3 means Bottom, and a number would silently mean a different dock if the enum
    // ever gained a member in the middle.
    std::string_view DockName(const EPanelDock dock)
    {
        switch (dock)
        {
        case EPanelDock::Left: return "left";
        case EPanelDock::Right: return "right";
        case EPanelDock::Top: return "top";
        case EPanelDock::Bottom: return "bottom";
        case EPanelDock::Floating: return "floating";
        case EPanelDock::Center:
        default: return "center";
        }
    }

    bool ParseDock(const std::string_view name, EPanelDock& out)
    {
        if (name == "left") { out = EPanelDock::Left; return true; }
        if (name == "right") { out = EPanelDock::Right; return true; }
        if (name == "top") { out = EPanelDock::Top; return true; }
        if (name == "bottom") { out = EPanelDock::Bottom; return true; }
        if (name == "floating") { out = EPanelDock::Floating; return true; }
        if (name == "center") { out = EPanelDock::Center; return true; }
        return false;
    }

    // Parses a float, leaving `out` untouched when the text is not a number.
    bool ParseFloat(const std::string_view text, float& out)
    {
        if (text.empty())
            return false;
        // std::from_chars for float is not available on every toolchain this targets, so strtof through a
        // NUL-terminated copy is what does the work. The copy is bounded by the field, which is one token.
        std::string copy(text);
        char* end = nullptr;
        const float value = std::strtof(copy.c_str(), &end);
        if (end == copy.c_str())
            return false;
        out = value;
        return true;
    }

    // Formats a float with enough precision to reproduce a ratio exactly enough that a reloaded layout looks the
    // same, and few enough digits that the file is readable.
    std::string FormatFloat(const float value)
    {
        char buffer[32] = {};
        const auto result = std::to_chars(buffer, buffer + sizeof(buffer) - 1u, value, std::chars_format::fixed, 4);
        if (result.ec != std::errc{})
            return "0";
        return std::string(buffer, result.ptr);
    }
} // namespace

std::vector<SavedPanelState> DockLayoutPersistence::Capture(
    const PanelRegistry& registry, const DockLayout& layout) const
{
    std::vector<SavedPanelState> saved;
    saved.reserve(registry.GetPanels().size());

    for (const auto& panel : registry.GetPanels())
    {
        if (!panel || !panel->GetSpec().persistLayout)
            continue;

        SavedPanelState state;
        state.identity = panel->GetIdentity();
        state.dock = panel->GetDock();
        state.opened = panel->IsOpened();
        state.floatingGroup = panel->GetFloatingGroup();
        state.splitRatio = layout.GetSideRatio(panel->GetDock());

        if (state.dock == EPanelDock::Floating)
        {
            // A floating panel's position is stored as a fraction of the surface, so a window resized between
            // sessions does not leave the panel at a pixel offset that is now off screen.
            const float width = layout.GetWidth();
            const float height = layout.GetHeight();
            const auto& rect = panel->GetRect();
            if (width > 0.0f && height > 0.0f)
            {
                state.floatingFraction = {
                    rect.x / width, rect.y / height,
                    rect.width / width, rect.height / height
                };
            }
        }

        saved.push_back(std::move(state));
    }

    return saved;
}

uint32_t DockLayoutPersistence::Restore(
    const std::vector<SavedPanelState>& saved, PanelRegistry& registry, DockLayout& layout)
{
    uint32_t restored = 0u;

    // The ratios are restored before any panel is touched: they describe the arrangement, not a panel, and
    // applying them later would move panels that were already given their rectangle.
    for (const auto& state : saved)
        layout.SetSideRatio(state.dock, state.splitRatio);

    for (const auto& state : saved)
    {
        auto* panel = registry.Find(state.identity);
        if (panel == nullptr || !panel->GetSpec().persistLayout)
            continue;

        panel->SetDock(state.dock);
        panel->SetOpened(state.opened);
        if (state.dock == EPanelDock::Floating)
            panel->SetFloatingGroup(state.floatingGroup);

        if (state.dock == EPanelDock::Floating && layout.GetWidth() > 0.0f && layout.GetHeight() > 0.0f)
        {
            const auto& fraction = state.floatingFraction;
            panel->SetRect({
                fraction.x * layout.GetWidth(), fraction.y * layout.GetHeight(),
                fraction.width * layout.GetWidth(), fraction.height * layout.GetHeight()
            });
        }

        ++restored;
    }

    return restored;
}

std::string DockLayoutPersistence::Serialise(const std::vector<SavedPanelState>& saved)
{
    std::string text;
    for (const auto& state : saved)
    {
        text += state.identity;
        text += kFieldSeparator;
        text += DockName(state.dock);
        text += kFieldSeparator;
        text += state.opened ? '1' : '0';
        text += kFieldSeparator;
        text += FormatFloat(state.splitRatio);
        text += kFieldSeparator;
        text += FormatFloat(state.floatingFraction.x);
        text += kFieldSeparator;
        text += FormatFloat(state.floatingFraction.y);
        text += kFieldSeparator;
        text += FormatFloat(state.floatingFraction.width);
        text += kFieldSeparator;
        text += FormatFloat(state.floatingFraction.height);
        text += kFieldSeparator;
        text += state.floatingGroup;
        text += kLineSeparator;
    }
    return text;
}

std::vector<SavedPanelState> DockLayoutPersistence::Deserialise(const std::string_view text)
{
    std::vector<SavedPanelState> saved;

    size_t cursor = 0u;
    while (cursor < text.size())
    {
        size_t lineEnd = text.find(kLineSeparator, cursor);
        if (lineEnd == std::string_view::npos)
            lineEnd = text.size();

        const auto line = text.substr(cursor, lineEnd - cursor);
        cursor = lineEnd + 1u;

        if (line.empty())
            continue;

        // Split into the fields. Eight fields is the pre-floating-group format and still restores;
        // nine adds the floating window key. A line with fewer is malformed and is skipped, which is
        // what makes a truncated file restore the panels before the truncation rather than nothing at all.
        std::vector<std::string_view> fields;
        size_t fieldStart = 0u;
        while (fieldStart <= line.size())
        {
            const size_t separator = line.find(kFieldSeparator, fieldStart);
            fields.push_back(line.substr(fieldStart,
                separator == std::string_view::npos ? std::string_view::npos : separator - fieldStart));
            if (separator == std::string_view::npos)
                break;
            fieldStart = separator + 1u;
        }

        if ((fields.size() != 8u && fields.size() != 9u) || fields[0].empty())
            continue;

        SavedPanelState state;
        state.identity = std::string(fields[0]);
        if (!ParseDock(fields[1], state.dock))
            continue;
        state.opened = fields[2] == "1";

        // A field that is not a number keeps the default the struct already holds, rather than failing the line:
        // a ratio that cannot be read is a layout that will look wrong, while a skipped line is a panel that
        // disappears from the arrangement entirely.
        ParseFloat(fields[3], state.splitRatio);
        ParseFloat(fields[4], state.floatingFraction.x);
        ParseFloat(fields[5], state.floatingFraction.y);
        ParseFloat(fields[6], state.floatingFraction.width);
        ParseFloat(fields[7], state.floatingFraction.height);
        if (fields.size() == 9u)
            state.floatingGroup = std::string(fields[8]);

        saved.push_back(std::move(state));
    }

    return saved;
}

bool DockLayoutPersistence::LoadFromFile(const std::string& path, std::vector<SavedPanelState>& out)
{
    // A missing file is the ordinary first run, not an error: a caller that had to distinguish it from a
    // malformed file would report a problem the first time the editor opened.
    if (!NLS::Core::FilesystemQuery::Exists(path).value)
        return false;

    std::ifstream file(path, std::ios::binary);
    if (!file)
        return false;

    std::ostringstream contents;
    contents << file.rdbuf();
    out = Deserialise(contents.str());
    return true;
}

bool DockLayoutPersistence::SaveToFile(const std::string& path, const std::vector<SavedPanelState>& saved)
{
    // The parent directory is created here rather than left to the caller because the path is usually one the
    // host computed from the project location, not one the user made. A first run that failed because the
    // directory did not exist yet would report a save error on a perfectly ordinary situation.
    const auto parent = std::filesystem::path(path).parent_path();
    if (!parent.empty())
    {
        // Ignored on purpose, as the original comment says: if the directory cannot be made, opening the file below
        // is what reports it.
        (void)NLS::Core::GetFileSystem().CreatePath(parent.string(), nullptr);
    }

    std::ofstream file(path, std::ios::binary | std::ios::trunc);
    if (!file)
        return false;

    file << Serialise(saved);
    return file.good();
}

bool DockLayoutPersistence::HasPendingChange(const std::vector<SavedPanelState>& current) const
{
    if (current.size() != m_lastSaved.size())
        return true;

    for (size_t index = 0u; index < current.size(); ++index)
    {
        const auto& next = current[index];
        const auto& previous = m_lastSaved[index];
        if (next.identity != previous.identity || next.dock != previous.dock ||
            next.opened != previous.opened || next.floatingGroup != previous.floatingGroup)
        {
            return true;
        }
        // The ratios are compared approximately: a panel dragged by a pixel produces a ratio that differs in the
        // last bits every frame, and a host that compared them exactly would rewrite the file continuously.
        const auto differs = [](const float left, const float right)
        {
            return (left > right ? left - right : right - left) > 0.0005f;
        };
        if (differs(next.splitRatio, previous.splitRatio))
            return true;
        if (differs(next.floatingFraction.x, previous.floatingFraction.x) ||
            differs(next.floatingFraction.y, previous.floatingFraction.y) ||
            differs(next.floatingFraction.width, previous.floatingFraction.width) ||
            differs(next.floatingFraction.height, previous.floatingFraction.height))
        {
            return true;
        }
    }
    return false;
}

void DockLayoutPersistence::MarkSaved(std::vector<SavedPanelState> saved)
{
    m_lastSaved = std::move(saved);
}
} // namespace NLS::UI
