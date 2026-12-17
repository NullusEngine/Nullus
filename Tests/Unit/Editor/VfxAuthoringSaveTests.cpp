#include <gtest/gtest.h>

#include "VFX/Authoring/VfxAuthoring.h"

#include <filesystem>
#include <fstream>
#include <string>

namespace
{
namespace fs = std::filesystem;
using namespace NLS::VFX;

class ScopedTree
{
public:
    ScopedTree()
    {
        m_root = fs::temp_directory_path() /
            ("nullus_vfx_save_" + std::to_string(reinterpret_cast<uintptr_t>(this)));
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

/// A system with an emitter, so Serialize produces something recognisable rather than an empty document.
std::unique_ptr<System> MakePopulatedSystem()
{
    auto system = CreateSystem("SaveGuardSystem");
    if (!system)
        return nullptr;
    Emitter emitter = CreateEmitter("Emitter");
    system->emitters.push_back(std::move(emitter));
    return system;
}
} // namespace

TEST(VfxAuthoringSaveTests, SavingToAFreshPathSucceeds)
{
    // The `exists(path)` half: with no destination there is nothing to protect, so the guard must not fire.
    ScopedTree tree;
    auto system = MakePopulatedSystem();
    ASSERT_NE(system, nullptr);

    const fs::path target = tree.Root() / "Fresh.vfx";
    std::string error;
    ASSERT_TRUE(Save(target, *system, error)) << "saving to a fresh path failed: " << error;

    EXPECT_TRUE(fs::exists(target));
    EXPECT_GT(fs::file_size(target), 0u);
}

TEST(VfxAuthoringSaveTests, SavingOverAValidSystemSourceSucceeds)
{
    // The other half: the destination EXISTS but IS a system source, so the legacy-asset protection must allow the
    // overwrite. An implementation that refused whenever the path existed would fail here.
    ScopedTree tree;
    auto system = MakePopulatedSystem();
    ASSERT_NE(system, nullptr);

    const fs::path target = tree.Root() / "Existing.vfx";
    std::string error;
    ASSERT_TRUE(Save(target, *system, error)) << "first save failed: " << error;

    std::string content;
    {
        std::ifstream input(target, std::ios::binary);
        content.assign(std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>());
    }
    ASSERT_TRUE(IsSystemSource(content))
        << "precondition: a saved file must itself be a system source";

    error.clear();
    EXPECT_TRUE(Save(target, *system, error))
        << "overwriting a valid system source must be allowed, not refused: " << error;
}

TEST(VfxAuthoringSaveTests, SavingOverANonSystemSourceIsRefused)
{
    // THE DATA-PROTECTION BRANCH. A file that exists but is not a system source must not be silently destroyed.
    ScopedTree tree;
    const fs::path target = tree.Root() / "Legacy.vfx";
    {
        std::ofstream output(target);
        output << "this is a legacy asset, not a system source";
    }
    ASSERT_TRUE(fs::exists(target));
    ASSERT_FALSE(IsSystemSource("this is a legacy asset, not a system source"))
        << "precondition: the legacy text must not be mistaken for a system source";

    auto system = MakePopulatedSystem();
    ASSERT_NE(system, nullptr);

    std::string error;
    EXPECT_FALSE(Save(target, *system, error))
        << "writing over a legacy asset must be refused";
    EXPECT_NE(error.find("Choose a new file"), std::string::npos)
        << "the refusal must say what to do; got: " << error;

    // And the legacy file must be intact: a refusal that truncated it anyway would be worse than no guard.
    std::string after;
    {
        std::ifstream input(target, std::ios::binary);
        after.assign(std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>());
    }
    EXPECT_EQ(after, "this is a legacy asset, not a system source")
        << "the refused save must leave the original file untouched";
}

TEST(VfxAuthoringSaveTests, ASavedSystemLoadsBackNonEmpty)
{
    // A round trip through the real file path. If Save wrote something Load cannot read, the earlier tests would
    // still pass because they only check that a file appeared.
    ScopedTree tree;
    auto system = MakePopulatedSystem();
    ASSERT_NE(system, nullptr);

    const fs::path target = tree.Root() / "RoundTrip.vfx";
    std::string error;
    ASSERT_TRUE(Save(target, *system, error)) << error;

    System loaded;
    error.clear();
    ASSERT_TRUE(Load(target, loaded, error)) << "loading a saved system failed: " << error;

    EXPECT_FALSE(loaded.emitters.empty())
        << "the emitter written by Save is missing after Load, so the round trip does not preserve content";
}
