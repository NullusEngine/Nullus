#include <gtest/gtest.h>

#include "Debug/VisualStudioExtensionInstaller.h"

#include <filesystem>
#include <fstream>
#include <string>

namespace
{
namespace fs = std::filesystem;
using namespace NLS::Editor;

class ScopedTree
{
public:
    ScopedTree()
    {
        m_root = fs::temp_directory_path() /
            ("nullus_vsix_" + std::to_string(reinterpret_cast<uintptr_t>(this)));
        fs::create_directories(m_root);
    }

    ~ScopedTree()
    {
        std::error_code ignored;
        fs::remove_all(m_root, ignored);
    }

    ScopedTree(const ScopedTree&) = delete;
    ScopedTree& operator=(const ScopedTree&) = delete;

    [[nodiscard]] const fs::path& Root() const { return m_root; }

private:
    fs::path m_root;
};

/**
 * An instance that passes the compatibility guard:
 *   compatible = true, and a NON-EMPTY installationPath.
 *
 * The path does not have to be a real Visual Studio install -- it only has to exist as a directory so that the
 * subsequent Common7/IDE/VSIXInstaller.exe lookup is well-formed. Nothing is launched successfully here, by design.
 */
VisualStudioInstance MakeCompatibleInstance(const fs::path& installationPath)
{
    VisualStudioInstance instance;
    instance.installationPath = installationPath;
    instance.version = "17.0";
    instance.edition = "Synthetic";
    instance.compatible = true;
    return instance;
}
} // namespace

TEST(VisualStudioVsixInstallTests, WithoutUserConfirmationNothingProceeds)
{
    // The safety gate: no confirmation means no launch, no matter how valid everything else is.
    ScopedTree tree;
    const fs::path vsix = tree.Root() / "Extension.vsix";
    std::ofstream(vsix) << "vsix-bytes";

    const VisualStudioInstance instance = MakeCompatibleInstance(tree.Root() / "VS");
    fs::create_directories(instance.installationPath);

    std::string error;
    EXPECT_FALSE(InstallVisualStudioExtension(instance, vsix, false, error));
    EXPECT_NE(error.find("requires explicit user confirmation"), std::string::npos)
        << "got: " << error;
}

TEST(VisualStudioVsixInstallTests, AnIncompatibleInstanceIsRefused)
{
    ScopedTree tree;
    const fs::path vsix = tree.Root() / "Extension.vsix";
    std::ofstream(vsix) << "vsix-bytes";

    VisualStudioInstance instance = MakeCompatibleInstance(tree.Root() / "VS");
    fs::create_directories(instance.installationPath);
    instance.compatible = false;

    std::string error;
    EXPECT_FALSE(InstallVisualStudioExtension(instance, vsix, true, error));
    EXPECT_NE(error.find("not compatible with the Nullus VSIX"), std::string::npos)
        << "got: " << error;
}

TEST(VisualStudioVsixInstallTests, AnEmptyInstallationPathIsRefusedTheSameWay)
{
    // The guard is `!compatible || installationPath.empty()`. A compatible instance with no path must hit the same
    // branch -- testing only the `!compatible` operand would leave this half unverified.
    ScopedTree tree;
    const fs::path vsix = tree.Root() / "Extension.vsix";
    std::ofstream(vsix) << "vsix-bytes";

    VisualStudioInstance instance = MakeCompatibleInstance({});
    instance.installationPath.clear();

    std::string error;
    EXPECT_FALSE(InstallVisualStudioExtension(instance, vsix, true, error));
    EXPECT_NE(error.find("not compatible with the Nullus VSIX"), std::string::npos)
        << "an empty installation path must be refused by the same guard; got: " << error;
}

TEST(VisualStudioVsixInstallTests, AMissingVsixIsReportedWithItsPath)
{
    // THE MIGRATED PROBE. Everything before it passes (confirmed, compatible, non-empty path), so the .vsix
    // existence test is the first guard that can fire. If the probe were deleted, this would fall through to the
    // launch attempt and fail with a different message -- so the assertion on the specific text is what verifies it.
    ScopedTree tree;
    const fs::path vsix = tree.Root() / "Absent.vsix";
    ASSERT_FALSE(fs::exists(vsix)) << "precondition: the VSIX must not exist";

    const VisualStudioInstance instance = MakeCompatibleInstance(tree.Root() / "VS");
    fs::create_directories(instance.installationPath);

    std::string error;
    EXPECT_FALSE(InstallVisualStudioExtension(instance, vsix, true, error));
    EXPECT_NE(error.find("The bundled Nullus VSIX does not exist"), std::string::npos)
        << "got: " << error;
    EXPECT_NE(error.find("Absent.vsix"), std::string::npos)
        << "the refusal should name the path it looked for; got: " << error;
}

TEST(VisualStudioVsixInstallTests, AnExistingVsixPassesTheProbeAndFailsAtTheLaunch)
{
    // THE POSITIVE CONTROL. With every guard satisfied, the function proceeds to launch VSIXInstaller.exe from the
    // synthetic instance, which does not contain one -- so it fails with a LAUNCH error, not a VSIX-missing error.
    //
    // That is what proves the test above is verifying the probe rather than the behaviour of a function that always
    // refuses. It needs no real Visual Studio: the failure is the expected outcome against a fabricated path.
    ScopedTree tree;
    const fs::path vsix = tree.Root() / "Present.vsix";
    std::ofstream(vsix) << "vsix-bytes";
    ASSERT_TRUE(fs::is_regular_file(vsix)) << "precondition";

    const VisualStudioInstance instance = MakeCompatibleInstance(tree.Root() / "SyntheticVS");
    fs::create_directories(instance.installationPath);

    std::string error;
    const bool installed = InstallVisualStudioExtension(instance, vsix, true, error);

    // The exact outcome is platform-dependent: Windows attempts the launch and fails; other platforms refuse with
    // "only supported on Windows". Either way it must NOT be the VSIX-missing message, which would mean the probe
    // rejected a file that exists.
    EXPECT_EQ(error.find("The bundled Nullus VSIX does not exist"), std::string::npos)
        << "an existing VSIX must not be reported as missing; got: " << error;

#if defined(_WIN32)
    EXPECT_FALSE(installed) << "launching against a synthetic instance should fail";
    EXPECT_NE(error.find("Unable to start"), std::string::npos)
        << "the failure should be the launch attempt, not the probe; got: " << error;
#else
    EXPECT_FALSE(installed);
    EXPECT_NE(error.find("only supported on Windows"), std::string::npos) << "got: " << error;
#endif
}
