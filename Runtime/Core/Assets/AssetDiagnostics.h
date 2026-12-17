#pragma once

#include "CoreDef.h"
#include "Assets/AssetId.h"

#include <filesystem>
#include <string>
#include <vector>

namespace NLS::Core
{
enum class AssetDiagnosticSeverity
{
    Info,
    Warning,
    Error
};

struct NLS_CORE_API AssetDiagnostic
{
    AssetDiagnosticSeverity severity = AssetDiagnosticSeverity::Info;
    std::string code;
    AssetId assetId;
    std::filesystem::path path;
    std::string message;
    friend bool operator==(const AssetDiagnostic&, const AssetDiagnostic&) = default;
};

using AssetDiagnostics = std::vector<AssetDiagnostic>;
}
