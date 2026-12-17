#pragma once
#include "PlatformDef.h"
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

namespace NLS::Platform
{
struct NativeDependencyInfo
{
    std::vector<std::string> imports, searchPaths;
    std::string identity;
};
// Mappings are pinned by default. Only a caller that has completed the entire
// module drain/cleanup protocol may opt into closing a mapping.
class NLS_PLATFORM_API NativeLibrary
{
public:
    explicit NativeLibrary(const std::filesystem::path& absolutePath,
        const std::vector<std::filesystem::path>& dependencies = {}, const std::filesystem::path& pluginRoot = {},
        std::shared_ptr<const void> contentLease = {});
    static void ValidateTarget(const std::filesystem::path& path,const std::string& platform,const std::string& architecture);
    static std::vector<std::string> WindowsImports(const std::filesystem::path& path);
    static bool IsWindowsSystemLibrary(const std::string& name);
    // Reads target file formats without executing code; usable by cross builds.
    static NativeDependencyInfo InspectDependencies(const std::filesystem::path& path, const std::string& platform);
    // Complete declared private closure, in dependency-before-user order.
    static std::vector<std::filesystem::path> AuditDependencies(const std::filesystem::path& binary,
        const std::string& platform, const std::string& architecture,
        const std::vector<std::filesystem::path>& declared, const std::filesystem::path& pluginRoot,
        bool release = false);
    ~NativeLibrary();
    NativeLibrary(const NativeLibrary&) = delete;
    NativeLibrary& operator=(const NativeLibrary&) = delete;
    void* Symbol(const char* name) const;
    void AllowUnload() { m_canUnload = true; }
    const std::filesystem::path& Path() const { return m_path; }
private:
    void RetainMapping();
    std::filesystem::path m_path;
    std::shared_ptr<const void> m_contentLease;
    void* m_handle = nullptr;
    std::vector<void*> m_dependencies;
    bool m_canUnload = false;
};
}
