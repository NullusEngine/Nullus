#pragma once
#include <Core/CoreDef.h>
#include <Input/InputReplay.h>
#include <filesystem>

namespace NLS::Core
{
// Versioned, self-contained journals. Session-local device references are
// retained here; ordinary action assets and user profiles never persist them.
NLS_CORE_API std::string SerializeInputReplay(std::span<const Input::InputReplayRecord> records);
NLS_CORE_API bool ParseInputReplay(std::string_view text, std::vector<Input::InputReplayRecord>& records, std::vector<std::string>& diagnostics);
NLS_CORE_API bool SaveInputReplay(const std::filesystem::path& path, std::span<const Input::InputReplayRecord> records, std::string& error);
NLS_CORE_API bool LoadInputReplay(const std::filesystem::path& path, std::vector<Input::InputReplayRecord>& records, std::vector<std::string>& diagnostics);
}
