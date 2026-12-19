#include <gtest/gtest.h>

#include "Core/TemplateManager.h"

#include <filesystem>
#include <fstream>
#include <string>

namespace
{
namespace fs = std::filesystem;
using namespace NLS;

class ScopedTree
{
public:
    ScopedTree()
    {
        m_root = fs::temp_directory_path() /
            ("nullus_templates_" + std::to_string(reinterpret_cast<uintptr_t>(this)));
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

    /// A template directory with the given id, optionally carrying a manifest and a content folder.
    fs::path MakeTemplate(const std::string& id, const std::string& manifest, const bool withContent)
    {
        const fs::path directory = m_root / "templates" / id;
        fs::create_directories(directory);
        if (!manifest.empty())
            std::ofstream(directory / "template.json") << manifest;
        if (withContent)
            // Lowercase: GetContentPath() reads "content", and the shipped templates under
            // App/Assets/Templates use that spelling. A case-sensitive host would not find "Content".
            fs::create_directories(directory / "content");
        return directory;
    }

private:
    fs::path m_root;
};

constexpr const char* kValidManifest =
    R"({"name":"Valid Template","description":"A template","category":"Core","sortOrder":1})";
} // namespace

TEST(TemplateManagerTests, AMissingRootLoadsNothingAndDoesNotThrow)
{
    // A fresh install has no templates directory. This must be a quiet empty result, not a crash.
    ScopedTree tree;
    TemplateManager manager;
    const fs::path missing = tree.Root() / "no-such-root";

    EXPECT_NO_THROW(manager.LoadTemplates(missing));
    EXPECT_TRUE(manager.GetTemplates().empty());
}

TEST(TemplateManagerTests, ARootThatIsAFileLoadsNothing)
{
    // THE CASE THAT MATTERS. A naive `exists` check would pass here -- the path exists -- and then fail later in a
    // less obvious way. The migrated condition keeps `!is_directory` as a second test precisely so this is a clean
    // "nothing to load" rather than a later error.
    ScopedTree tree;
    const fs::path fileRoot = tree.Root() / "templates-is-a-file";
    std::ofstream(fileRoot) << "not a directory";

    ASSERT_TRUE(fs::exists(fileRoot)) << "precondition: the path must exist";
    ASSERT_FALSE(fs::is_directory(fileRoot)) << "precondition: the path must be a file";

    TemplateManager manager;
    EXPECT_NO_THROW(manager.LoadTemplates(fileRoot));
    EXPECT_TRUE(manager.GetTemplates().empty())
        << "a root that is a file must load nothing, which a collapsed exists-only check would not guarantee";
}

TEST(TemplateManagerTests, ADirectoryWithoutAManifestIsNotATemplate)
{
    ScopedTree tree;
    tree.MakeTemplate("empty", "", false);

    TemplateManager manager;
    manager.LoadTemplates(tree.Root() / "templates");
    EXPECT_TRUE(manager.GetTemplates().empty())
        << "a directory without template.json is not a template";
}

TEST(TemplateManagerTests, AValidTemplateLoadsWithItsMetadata)
{
    ScopedTree tree;
    tree.MakeTemplate("valid", kValidManifest, true);

    TemplateManager manager;
    manager.LoadTemplates(tree.Root() / "templates");

    ASSERT_EQ(manager.GetTemplates().size(), 1u);
    const ProjectTemplate& loaded = manager.GetTemplates().front();
    EXPECT_EQ(loaded.id, "valid");
    EXPECT_EQ(loaded.name, "Valid Template");
    EXPECT_EQ(loaded.description, "A template");
    EXPECT_EQ(loaded.sortOrder, 1);
}

TEST(TemplateManagerTests, HasContentFollowsTheContentDirectoryProbe)
{
    // The `exists(GetContentPath())` site. A template with a Content directory reports true; one without reports
    // false. Both must be reachable, or the probe is not a probe.
    ScopedTree tree;
    tree.MakeTemplate("with-content", kValidManifest, true);
    tree.MakeTemplate("without-content", kValidManifest, false);

    TemplateManager manager;
    manager.LoadTemplates(tree.Root() / "templates");
    ASSERT_EQ(manager.GetTemplates().size(), 2u);

    for (const ProjectTemplate& loaded : manager.GetTemplates())
    {
        const bool expected = loaded.id == "with-content";
        EXPECT_EQ(loaded.HasContent(), expected)
            << "template '" << loaded.id << "' reported the wrong content state";
    }
}

TEST(TemplateManagerTests, GetTemplateByIdFindsWhatLoadTemplatesRead)
{
    // A coupling check: the loader indexes by directory name, so a lookup by that name must find it.
    ScopedTree tree;
    tree.MakeTemplate("findme", kValidManifest, true);

    TemplateManager manager;
    manager.LoadTemplates(tree.Root() / "templates");

    ASSERT_NE(manager.GetTemplateById("findme"), nullptr);
    EXPECT_EQ(manager.GetTemplateById("findme")->id, "findme");
    EXPECT_EQ(manager.GetTemplateById("absent"), nullptr)
        << "an unknown id must return null, not a default-constructed template";
}
