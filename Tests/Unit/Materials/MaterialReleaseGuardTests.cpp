#include <gtest/gtest.h>

#include "MaterialCompiler/MaterialCooker.h"
#include "Assets/AssetId.h"

#include <filesystem>
#include <string>

namespace
{
namespace fs = std::filesystem;
using namespace NLS::MaterialCompiler;

class ScopedRoot
{
public:
    ScopedRoot()
    {
        m_root = fs::temp_directory_path() /
            ("nullus_material_guard_" + std::to_string(reinterpret_cast<uintptr_t>(this)));
        fs::create_directories(m_root);
    }

    ~ScopedRoot()
    {
        std::error_code ignored;
        fs::remove_all(m_root, ignored);
    }

    ScopedRoot(const ScopedRoot&) = delete;
    ScopedRoot& operator=(const ScopedRoot&) = delete;

    [[nodiscard]] const fs::path& Root() const { return m_root; }

private:
    fs::path m_root;
};

/**
 * Options that satisfy the FIRST precondition (identified materials, valid shader id, non-empty output root), so the
 * call reaches the ArtifactDB guard. Nothing here needs to compile: the guard is checked before any compilation.
 */
MaterialCookOptions MakeOptions(const fs::path& outputRoot)
{
    MaterialCookOptions options;
    options.outputRoot = outputRoot;
    options.shaderId = NLS::Core::AssetId::New();
    return options;
}

/// One material entry, so `materials.empty()` is false.
MaterialCookEntry MakeEntry()
{
    MaterialCookEntry entry;
    return entry;
}

bool ReportsReleaseAlreadyExists(const MaterialCookResult& result)
{
    return result.error.find("Material release already exists") != std::string::npos;
}

bool ReportsMissingPreconditions(const MaterialCookResult& result)
{
    return result.error.find("needs identified materials") != std::string::npos;
}
} // namespace

TEST(MaterialReleaseGuardTests, APreexistingArtifactDatabaseIsRefusedByTheReleaseGuard)
{
    ScopedRoot root;
    const fs::path release = root.Root() / "Release";
    fs::create_directories(release / "Library" / "ArtifactDB");

    const NLS::Render::ShaderLabAssetDesc shader{};
    const NLS::Render::MaterialParameterSchema schema{};
    std::vector<MaterialCookEntry> materials { MakeEntry() };

    const MaterialCookResult result =
        CookMaterialFamily(shader, schema, materials, MakeOptions(release));

    EXPECT_TRUE(ReportsReleaseAlreadyExists(result))
        << "a pre-existing ArtifactDB must be refused with the specific message; got: " << result.error;
}

TEST(MaterialReleaseGuardTests, AFreshOutputRootDoesNotTripTheReleaseGuard)
{
    // The control: without this, an implementation that refused every publication would satisfy the test above.
    ScopedRoot root;
    const fs::path release = root.Root() / "FreshRelease";

    const NLS::Render::ShaderLabAssetDesc shader{};
    const NLS::Render::MaterialParameterSchema schema{};
    std::vector<MaterialCookEntry> materials { MakeEntry() };

    const MaterialCookResult result =
        CookMaterialFamily(shader, schema, materials, MakeOptions(release));

    EXPECT_FALSE(ReportsReleaseAlreadyExists(result))
        << "a fresh output root must not be reported as an existing release; got: " << result.error;
}

TEST(MaterialReleaseGuardTests, TheGuardResolvesUnderTheRequestedRootOnly)
{
    // An ArtifactDB under a DIFFERENT root must not trip the guard. Both tests above create their directory under
    // the root they pass, so an implementation resolving against the working directory would still pass them.
    ScopedRoot root;
    const fs::path other = root.Root() / "OtherRelease";
    fs::create_directories(other / "Library" / "ArtifactDB");

    const fs::path fresh = root.Root() / "FreshAgain";
    const NLS::Render::ShaderLabAssetDesc shader{};
    const NLS::Render::MaterialParameterSchema schema{};
    std::vector<MaterialCookEntry> materials { MakeEntry() };

    const MaterialCookResult result =
        CookMaterialFamily(shader, schema, materials, MakeOptions(fresh));

    EXPECT_FALSE(ReportsReleaseAlreadyExists(result))
        << "the guard must look under the requested output root, not anywhere else";
}

TEST(MaterialReleaseGuardTests, ThePreconditionCheckStillPrecedesTheReleaseGuard)
{
    // Order matters: the precondition message must win when materials are empty, because that is the clearer
    // diagnosis. If the release guard ran first, an existing ArtifactDB would mask the real problem.
    ScopedRoot root;
    const fs::path release = root.Root() / "Release";
    fs::create_directories(release / "Library" / "ArtifactDB");

    const NLS::Render::ShaderLabAssetDesc shader{};
    const NLS::Render::MaterialParameterSchema schema{};
    const std::vector<MaterialCookEntry> noMaterials;

    const MaterialCookResult result =
        CookMaterialFamily(shader, schema, noMaterials, MakeOptions(release));

    EXPECT_TRUE(ReportsMissingPreconditions(result))
        << "empty materials must be diagnosed before the release guard; got: " << result.error;
}
