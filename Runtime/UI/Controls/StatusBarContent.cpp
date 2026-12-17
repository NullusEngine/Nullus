#include "UI/Controls/StatusBarContent.h"

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace NLS::UI
{
    namespace
    {
        // The one place the FPS line is worded. A rate that is not known yet is "--" rather than
        // "0.0", because zero frames per second is a real state and a startup placeholder is not.
        std::string FrameRateText(const float rate)
        {
            if (rate <= 0.0f)
                return "FPS: --";

            char buffer[32] {};
            std::snprintf(buffer, sizeof(buffer), "FPS: %.1f", rate);
            return buffer;
        }

        // One decimal place, matching the percentage the bar has always shown.
        std::string PercentText(const float progress)
        {
            return std::to_string(static_cast<int>(std::round(progress * 100.0f))) + "%";
        }
    } // namespace

    std::string ToSingleLine(const std::string& text)
    {
        std::string result = text;
        for (auto& character : result)
        {
            if (character == '\r' || character == '\n' || character == '\t')
                character = ' ';
        }
        return result;
    }

    StatusBarContent BuildStatusBarContent(const StatusBarInput& input)
    {
        StatusBarContent content;

        content.level = input.level;
        content.message = input.hasMessage ? ToSingleLine(input.message) : std::string("Ready");

        // The task column is the only field whose text depends on how many tasks are running, so
        // the three cases are decided here rather than in the drawing code.
        content.runningTaskCount = input.runningTaskCount;
        if (input.runningTaskCount == 1u)
        {
            // A task that has been asked to cancel says so: its title tells a user who already
            // pressed cancel nothing about why it is still running.
            content.taskText = input.singleTaskCancellationRequested
                ? std::string("Cancelling...")
                : input.singleTaskTitle;
            if (!input.singleTaskCancellationRequested)
                content.taskText = "1 task: " + content.taskText;

            content.hasTaskProgress = input.hasSingleTaskProgress;
            content.taskProgress = input.hasSingleTaskProgress
                ? (std::clamp)(input.singleTaskProgress, 0.0f, 1.0f)
                : 0.0f;
            if (content.hasTaskProgress && !input.singleTaskCancellationRequested)
                content.taskText += " " + PercentText(content.taskProgress);
        }
        else if (input.runningTaskCount > 1u)
        {
            content.taskText = std::to_string(input.runningTaskCount) + " tasks running";
        }
        else
        {
            content.taskText = "Background Tasks";
        }

        // Reflection diagnostics are only worth a column when there is something to report;
        // an all-zero line would take width away from the message to say nothing.
        content.reflectionErrors = input.reflectionErrors;
        content.reflectionWarnings = input.reflectionWarnings;
        if (input.reflectionErrors != 0u || input.reflectionWarnings != 0u)
        {
            content.reflectionText = "Reflection: " + std::to_string(input.reflectionErrors) + " E / " +
                std::to_string(input.reflectionWarnings) + " W";
        }

        content.frameRateText = FrameRateText(input.frameRate);
        return content;
    }
}
