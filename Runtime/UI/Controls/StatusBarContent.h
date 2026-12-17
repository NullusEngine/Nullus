#pragma once

#include "UI/UIDef.h"

#include <cstdint>
#include <string>

namespace NLS::UI
{
    // The level a status line reports, mirroring the editor's log levels without depending
    // on them.
    //
    // The core does not link the logging subsystem, and teaching it the editor's level enum
    // would make the shared header depend on a runtime concern it has no use for. The host
    // maps its own levels onto this one, which is a single switch at the boundary.
    enum class EStatusLevel : uint8_t
    {
        Quiet,
        Info,
        Warning,
        Error,
    };

    // What the status bar has to say, already resolved into text.
    //
    // This is the part of a status bar that does not need a window: which line is current,
    // how the four fields are worded, and what each one is worth when the available width
    // changes. A host that draws it asks for this and lays it out; a check can assert on it
    // without a window at all.
    struct StatusBarContent
    {
        // The newest log line, or an empty string when there is none.
        std::string message;
        EStatusLevel level = EStatusLevel::Quiet;

        // The background-task summary: "Background Tasks" when idle, the running task's own
        // text while one runs, or a count while several do.
        std::string taskText;
        // Zero when idle. Non-zero means the task column shows a spinner and an indent, so the
        // text has to be short enough to sit beside those.
        uint32_t runningTaskCount = 0u;
        // Normalised 0..1, or nothing when the running task cannot report progress. A bar is
        // drawn from this; a task with no progress shows none rather than an empty bar.
        bool hasTaskProgress = false;
        float taskProgress = 0.0f;

        // "Reflection: N E / M W", empty when there is nothing to report.
        std::string reflectionText;
        uint32_t reflectionErrors = 0u;
        uint32_t reflectionWarnings = 0u;

        // "FPS: --" until a rate is known.
        std::string frameRateText;
    };

    // What a caller knows about its own state, before it is turned into text.
    //
    // Separating this from StatusBarContent is what keeps the wording in one place: the
    // editor's status bar and any future one produce the same words from the same input
    // instead of each phrasing the FPS line slightly differently.
    struct StatusBarInput
    {
        bool hasMessage = false;
        EStatusLevel level = EStatusLevel::Quiet;
        std::string message;

        uint32_t runningTaskCount = 0u;
        // Set when exactly one task is running, which is when its own title is shown.
        std::string singleTaskTitle;
        bool singleTaskCancellationRequested = false;
        bool hasSingleTaskProgress = false;
        float singleTaskProgress = 0.0f;

        uint32_t reflectionErrors = 0u;
        uint32_t reflectionWarnings = 0u;

        float frameRate = 0.0f;
    };

    // Turns one frame's input into the bar's text.
    //
    // A task that has been asked to cancel says so instead of its title: the title means
    // nothing to a user who has already pressed cancel, and the request not having landed
    // yet is what the bar is best placed to show.
    [[nodiscard]] NLS_UI_API StatusBarContent BuildStatusBarContent(const StatusBarInput& input);

    // Collapses tabs and newlines to spaces so a multi-line log message stays one line.
    //
    // A status bar is one line high; a message that carried a newline would draw past it or
    // be clipped mid-glyph. Collapsing here rather than at each call site is what keeps every
    // field on the bar one line.
    [[nodiscard]] NLS_UI_API std::string ToSingleLine(const std::string& text);
}
