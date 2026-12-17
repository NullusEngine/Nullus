#pragma once

#include "PlatformDef.h"

#include <filesystem>
#include <optional>
#include <string>

namespace NLS::Platform
{
/** Returns the product version embedded in an executable when the host format provides one. */
[[nodiscard]] NLS_PLATFORM_API std::optional<std::string> GetExecutableProductVersion(
    const std::filesystem::path& executablePath);
}
