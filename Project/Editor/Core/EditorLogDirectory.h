#pragma once

#include <filesystem>
#include <string>

#include <Core/Filesystem/FileSystem.h>
#include <Debug/FileHandler.h>

namespace NLS::Editor
{
/**
 * @brief Creates `<projectPath>/Logs` and points the file log handler at it.
 * @param projectPath Project root that receives the Logs folder.
 * @param diagnostics Receives the failure reason when the directory cannot be created.
 * @return True when the directory exists and the handler writes there.
 * @note The handler's default path is relative to the working directory, so a host that logs
 * during startup must call this before its first log line or the records land in the directory
 * the process was launched from.
 */
inline bool InitializeProjectLogDirectory(const std::string& projectPath, std::string* diagnostics = nullptr)
{
    const auto logDirectory = std::filesystem::path(projectPath) / "Logs";
    std::string directoryDiagnostics;
    if (!NLS::Core::GetFileSystem().CreatePath(logDirectory.string(), &directoryDiagnostics))
    {
        if (diagnostics != nullptr)
        {
            *diagnostics = "Failed to create editor log directory: " + logDirectory.string();
            if (!directoryDiagnostics.empty())
                *diagnostics += " (" + directoryDiagnostics + ")";
        }
        return false;
    }

    NLS::Debug::FileHandler::SetLogFilePath(logDirectory.string());
    return true;
}
} // namespace NLS::Editor
