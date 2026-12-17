#include <gtest/gtest.h>

#include "UI/Controls/PanelTreeBuilders.h"
#include "UI/Core/UIElement.h"
#include "UI/Documents/UIDocument.h"
#include "UI/Styling/UIStyleSheet.h"

#include <Math/Color.h>

#include <filesystem>
#include <functional>
#include <memory>

TEST(LauncherUiAssetTests, RealLauncherNxmlImportsItsUssShell)
{
    const auto repositoryRoot = std::filesystem::path(NLS_ROOT_DIR);
    const auto sourcePath = repositoryRoot / "Project" / "Launcher" / "Assets" / "Launcher.nxml";
    std::vector<NLS::UI::UIDocumentDiagnostic> diagnostics;
    const auto document = NLS::UI::UIDocument::LoadFromFile(sourcePath, &diagnostics);
    ASSERT_TRUE(document.has_value()) << (diagnostics.empty() ? "" : diagnostics.front().message);
    ASSERT_NE(document->GetAsset(), nullptr);
    ASSERT_NE(document->GetAsset()->GetRoot(), nullptr);
    EXPECT_EQ(document->GetAsset()->GetRoot()->name, "launcher-root");
    // The shell owns the static chrome (sidebar, status bar) and leaves the page
    // body to the host, which swaps a page document into hub-page-host.
    EXPECT_FALSE(document->GetAsset()->GetRoot()->children.empty());
    const std::function<bool(const NLS::UI::VisualElementAsset&)> hasPageHost =
        [&hasPageHost](const NLS::UI::VisualElementAsset& node)
        {
            if (node.name == "hub-page-host")
                return true;
            for (const auto& child : node.children)
                if (child != nullptr && hasPageHost(*child))
                    return true;
            return false;
        };
    EXPECT_TRUE(hasPageHost(*document->GetAsset()->GetRoot()));
    ASSERT_EQ(document->GetStyleSheets().size(), 1u);
    ASSERT_EQ(document->GetAsset()->GetStyleSheets().size(), 1u);
    EXPECT_EQ(document->GetAsset()->GetStyleSheets().front(), "Launcher.nss");
    EXPECT_NE(document->GetStyleSheets().front(), nullptr);

    const auto instance = document->Instantiate();
    ASSERT_NE(instance, nullptr);
    EXPECT_NE(instance->GetElementByName("launcher-root"), nullptr);
    EXPECT_NE(instance->GetElementByName("hub-page-host"), nullptr);
}

TEST(LauncherUiAssetTests, DynamicLauncherTemplatesAreTypedAssets)
{
    const auto repositoryRoot = std::filesystem::path(NLS_ROOT_DIR);
    const auto templatesRoot = repositoryRoot / "Project" / "Launcher" / "Assets" / "Templates";
    struct Case
    {
        const char* templateName;
        const char* rootName;
        const char* childName;
    };
    const Case cases[]
    {
        { "ProjectRow", "project-row", "project-row-name" },
        { "InstallRow", "install-row", "install-row-version" },
        { "TemplateCard", "template-card", "template-card-name" },
    };
    for (const auto& entry : cases)
    {
        std::vector<NLS::UI::UIDocumentDiagnostic> diagnostics;
        const auto document = NLS::UI::UIDocument::LoadFromFile(
            templatesRoot / (std::string(entry.templateName) + ".nxml"), &diagnostics);
        ASSERT_TRUE(document.has_value()) << entry.templateName << ": "
            << (diagnostics.empty() ? "" : diagnostics.front().message);
        ASSERT_NE(document->GetAsset(), nullptr);
        ASSERT_NE(document->GetAsset()->GetRoot(), nullptr);
        EXPECT_EQ(document->GetAsset()->GetRoot()->name, entry.rootName);
        const auto instance = document->Instantiate();
        ASSERT_NE(instance, nullptr);
        EXPECT_NE(instance->GetElementByName(entry.rootName), nullptr);
        EXPECT_NE(instance->GetElementByName(entry.childName), nullptr);
    }
}

TEST(LauncherUiAssetTests, ProjectsHeaderReservesTheRowActionsColumn)
{
    const auto repositoryRoot = std::filesystem::path(NLS_ROOT_DIR);
    std::vector<NLS::UI::UIDocumentDiagnostic> diagnostics;
    const auto document = NLS::UI::UIDocument::LoadFromFile(
        repositoryRoot / "Project" / "Launcher" / "Assets" / "Pages" / "Projects.nxml", &diagnostics);
    ASSERT_TRUE(document.has_value()) << (diagnostics.empty() ? "" : diagnostics.front().message);
    const auto instance = document->Instantiate();
    ASSERT_NE(instance, nullptr);
    // The row's last cell is the 40pt more button. Without a matching header column the
    // flexible name/path widths differ between header and row and every later column shifts.
    auto* actions = instance->GetElementByName("projects-col-actions");
    ASSERT_NE(actions, nullptr);
    EXPECT_TRUE(actions->HasClass("project-column-actions"));
}

TEST(LauncherUiAssetTests, ProjectContextMenuUsesHubTokens)
{
    const auto repositoryRoot = std::filesystem::path(NLS_ROOT_DIR);
    std::vector<NLS::UI::UIStyleDiagnostic> diagnostics;
    const auto sheet = NLS::UI::UIStyleSheet::LoadFromFile(
        repositoryRoot / "Project" / "Launcher" / "Assets" / "Launcher.nss", &diagnostics);
    ASSERT_TRUE(sheet.has_value()) << (diagnostics.empty() ? "" : diagnostics.front().message);

    NLS::UI::PanelTreeSizes sizes;
    sizes.surfaceWidth = 400.0f;
    sizes.surfaceHeight = 300.0f;
    sizes.inset = 8.0f;
    sizes.labelHeight = 36.0f;
    std::vector<NLS::UI::ContextMenuEntrySpec> entries;
    entries.push_back({ "Open", false, 0u, true });
    entries.push_back({ "", false, 0u, true, true, "" });
    entries.push_back({ "Choose editor version", false, 0u, false });
    auto overlay = NLS::UI::BuildContextMenuTree(sizes, 20.0f, 20.0f, entries);
    ASSERT_NE(overlay, nullptr);
    ASSERT_FALSE(overlay->GetChildren().empty());
    auto* menu = overlay->GetChildren().front().get();
    ASSERT_NE(menu, nullptr);
    ASSERT_EQ(menu->GetChildren().size(), 3u);
    auto* enabledRow = menu->GetChildren()[0].get();
    auto* separator = menu->GetChildren()[1].get();
    auto* disabledRow = menu->GetChildren()[2].get();
    ASSERT_NE(enabledRow, nullptr);
    ASSERT_NE(separator, nullptr);
    ASSERT_NE(disabledRow, nullptr);
    EXPECT_TRUE(menu->HasClass("context-menu"));
    EXPECT_TRUE(enabledRow->HasClass("context-menu-row"));
    EXPECT_TRUE(separator->HasClass("context-menu-separator"));

    auto root = std::make_unique<NLS::UI::UIElement>(NLS::UI::UIElementType::Panel, "launcher-root");
    root->AddClass("launcher-root");
    root->AddChild(std::move(overlay));
    sheet->Apply(*root);

    const auto hubColor = [](const float red, const float green, const float blue)
    {
        return NLS::Maths::Color{ red / 255.0f, green / 255.0f, blue / 255.0f, 1.0f };
    };
    EXPECT_EQ(menu->GetStyle().backgroundColor, hubColor(37.0f, 37.0f, 38.0f));
    EXPECT_EQ(menu->GetStyle().borderColor, hubColor(56.0f, 56.0f, 56.0f));
    EXPECT_EQ(menu->GetStyle().borderWidth, 1.0f);
    EXPECT_EQ(enabledRow->GetStyle().backgroundColor.a, 0.0f);
    EXPECT_EQ(enabledRow->GetStyle().color, hubColor(228.0f, 228.0f, 228.0f));
    EXPECT_EQ(disabledRow->GetStyle().color, hubColor(102.0f, 102.0f, 102.0f));
    EXPECT_EQ(separator->GetStyle().backgroundColor, hubColor(56.0f, 56.0f, 56.0f));

    enabledRow->SetHovered(true);
    sheet->Apply(*root);
    EXPECT_EQ(enabledRow->GetStyle().backgroundColor, hubColor(51.0f, 51.0f, 51.0f));
}
