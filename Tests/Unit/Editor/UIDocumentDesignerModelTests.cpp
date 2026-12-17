#include <gtest/gtest.h>

#include "Components/UICanvasComponent.h"
#include "UI/Documents/UIDocument.h"
#include "Guid.h"
#include "ServiceLocator.h"
#include "Panels/UIDocumentDesigner.h"
#include "UI/Core/UIElement.h"
#include "UI/UIDocumentDesignerModel.h"
#include "UI/Documents/VisualTreeAssetCodec.h"
#include "Undo/UndoBlobStore.h"
#include "Undo/EditorUndoService.h"

#include <algorithm>
#include <array>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace
{
class ScopedUIDocumentTestDirectory final
{
public:
    ScopedUIDocumentTestDirectory()
        : m_path(std::filesystem::temp_directory_path() /
            ("NullusUIDocumentDesigner_" + NLS::Guid::New().ToString()))
    {
        std::error_code error;
        std::filesystem::create_directories(m_path, error);
        EXPECT_FALSE(error);
    }

    ~ScopedUIDocumentTestDirectory()
    {
        std::error_code error;
        std::filesystem::remove_all(m_path, error);
    }

    [[nodiscard]] const std::filesystem::path& GetPath() const { return m_path; }

    std::filesystem::path Write(std::filesystem::path relativePath, const std::string& contents) const
    {
        const auto path = m_path / std::move(relativePath);
        std::error_code error;
        std::filesystem::create_directories(path.parent_path(), error);
        EXPECT_FALSE(error);
        std::ofstream output(path, std::ios::binary | std::ios::trunc);
        EXPECT_TRUE(output.good());
        output << contents;
        EXPECT_TRUE(output.good());
        return path;
    }

private:
    std::filesystem::path m_path;
};

class ScopedEditorUndoService final
{
public:
    ScopedEditorUndoService()
    {
        NLS::Core::ServiceLocator::Remove<NLS::Editor::EditorUndoService>();
        NLS::Core::ServiceLocator::Provide(m_service);
    }

    ~ScopedEditorUndoService()
    {
        NLS::Core::ServiceLocator::Remove<NLS::Editor::EditorUndoService>();
    }

    [[nodiscard]] NLS::Editor::EditorUndoService& Get() { return m_service; }

private:
    NLS::Editor::EditorUndoService m_service;
};

}

TEST(UIDocumentDesignerModelTests, BuilderWorkspaceInsertsPreviewsAndSavesControls)
{
    ScopedUIDocumentTestDirectory directory;
    ScopedEditorUndoService undo;
    const auto path = directory.Write("Assets/UI/Window.nxml",
                                      NLS::Editor::UIDocumentDesignerModel::CreateDocumentSource("Window"));
    NLS::Editor::UIDocumentDesigner designer("UI Designer", true);
    ASSERT_TRUE(designer.OpenDocument(path));
    auto root = designer.BuildContent(1100, 720);
    ASSERT_NE(root->FindByName("library"), nullptr);
    ASSERT_NE(root->FindByName("hierarchy"), nullptr);
    ASSERT_NE(root->FindByName("document-preview"), nullptr);
    ASSERT_NE(root->FindByName("inspector-title"), nullptr);
    const auto click = [&](const char* name)
    {
        auto* target = root->FindByName(name);
        ASSERT_NE(target, nullptr) << name;
        NLS::UI::UIEvent event;
        event.type = NLS::UI::UIEventType::Click;
        event.target = target;
        event.currentTarget = target;
        target->InvokeEventListeners(event, false);
        root = designer.BuildContent(1100, 720);
    };
    click("library/Controls");
    EXPECT_EQ(root->FindByName("add/ProgressBar"), nullptr);
    click("library/Controls");
    click("add/ProgressBar");
    ASSERT_TRUE(designer.IsCommandEnabled("save"));
    EXPECT_TRUE(designer.ExecuteCommand("frame-selection"));
    click("NXML");
    ASSERT_NE(root->FindByName("source-view"), nullptr);
    bool found = false;
    for (const auto& line : root->FindByName("source-view")->GetChildren())
        found |= line->GetText().find("ProgressBar") != std::string::npos;
    EXPECT_TRUE(found);
    click("NSS");
    ASSERT_NE(root->FindByName("line/1"), nullptr);
    EXPECT_EQ(root->FindByName("line/1")->GetText(), "No loaded style sheets");
    click("NSS");
    EXPECT_EQ(root->FindByName("source-view"), nullptr);
    ASSERT_TRUE(designer.ExecuteCommand("undo"));
    ASSERT_TRUE(designer.ExecuteCommand("redo"));
    ASSERT_TRUE(designer.ExecuteCommand("save"));
    const auto reloaded = NLS::UI::UIDocument::LoadFromFile(path);
    ASSERT_TRUE(reloaded);
    ASSERT_EQ(reloaded->GetRootAsset().children.size(), 1u);
    EXPECT_EQ(reloaded->GetRootAsset().children[0]->xmlType, "ProgressBar");
}

TEST(UIDocumentDesignerModelTests, BuilderTogglesSheetClassesWithoutReplacingOtherClasses)
{
    ScopedUIDocumentTestDirectory directory;
    ScopedEditorUndoService undo;
    directory.Write("Assets/UI/Theme.nss", ".pane > Button.primary:hover { opacity: 0.5; }");
    const auto path = directory.Write("Assets/UI/Window.nxml", R"(
<NXML xmlns:ui="nullus:ui">
    <style src="Theme.nss" />
    <ui:VisualElement node-guid="76543210-1234-4678-9abc-def123456789" name="Window" class="existing" />
</NXML>)");
    NLS::Editor::UIDocumentDesigner designer("UI Designer", true);
    ASSERT_TRUE(designer.OpenDocument(path));
    const auto click = [&](const std::string& name)
    {
        auto root = designer.BuildContent(1100, 720);
        auto* target = root->FindByName(name);
        ASSERT_NE(target, nullptr) << name;
        NLS::UI::UIEvent event;
        event.type = NLS::UI::UIEventType::Click;
        event.target = target;
        event.currentTarget = target;
        target->InvokeEventListeners(event, false);
    };
    const auto source = NLS::UI::UIDocument::LoadFromFile(path);
    ASSERT_TRUE(source);
    click("node/" + source->GetRootAsset().nodeGuid.ToString());
    click("NSS");
    click("class/pane");
    ASSERT_TRUE(designer.ExecuteCommand("save"));
    const auto saved = NLS::UI::UIDocument::LoadFromFile(path);
    ASSERT_TRUE(saved);
    EXPECT_EQ(saved->GetRootAsset().classes, (std::vector<std::string>{"existing", "pane"}));
    click("class/pane");
    ASSERT_TRUE(designer.ExecuteCommand("save"));
    const auto removed = NLS::UI::UIDocument::LoadFromFile(path);
    ASSERT_TRUE(removed);
    EXPECT_EQ(removed->GetRootAsset().classes, (std::vector<std::string>{"existing"}));
}

TEST(UIDocumentDesignerModelTests, NewDocumentIsRuntimeValidAndEmpty)
{
    using NLS::Editor::UIDocumentDesignerModel;

    std::vector<NLS::UI::UIDocumentDiagnostic> diagnostics;
    const auto document = NLS::UI::UIDocument::LoadFromSource(
        UIDocumentDesignerModel::CreateDocumentSource("Hud"),
        &diagnostics);
    ASSERT_TRUE(document.has_value());
    EXPECT_TRUE(diagnostics.empty());
    // Copy the imported constant before comparing: binding it to a reference
    // would ODR-use the DLL-imported static member, which MinGW does not export.
    const uint32_t expectedSchemaVersion = NLS::UI::UIDocument::CurrentSchemaVersion;
    EXPECT_EQ(document->GetSchemaVersion(), expectedSchemaVersion);
    EXPECT_EQ(document->GetRootAsset().name, "Hud");
    EXPECT_TRUE(document->GetRootAsset().children.empty());
}

TEST(UIDocumentDesignerModelTests, EditsUndoRedoAndSaveKeepStableIdentifiers)
{
    using NLS::Editor::UIDocumentDesignerModel;

    ScopedUIDocumentTestDirectory directory;
    ScopedEditorUndoService undo;
    const auto sourcePath = directory.Write(
        "Assets/UI/Hud.ui",
        UIDocumentDesignerModel::CreateDocumentSource("Hud"));

    UIDocumentDesignerModel model;
    ASSERT_TRUE(model.Load(sourcePath));
    const auto documentId = model.GetDocument().GetDocumentId();
    const auto rootGuid = model.GetRootGuid();

    ASSERT_TRUE(model.AddChild(rootGuid, "Button"));
    const auto childGuid = model.GetSelectedNodeGuid();
    ASSERT_FALSE(childGuid.empty());
    ASSERT_NE(model.FindNode(childGuid), nullptr);

    ASSERT_TRUE(undo.Get().RequestUndo().Succeeded());
    EXPECT_EQ(model.FindNode(childGuid), nullptr);
    ASSERT_TRUE(undo.Get().RequestRedo().Succeeded());
    ASSERT_NE(model.FindNode(childGuid), nullptr);
    EXPECT_EQ(model.GetDocument().GetDocumentId(), documentId);

    ASSERT_TRUE(model.Save());

    UIDocumentDesignerModel reloaded;
    ASSERT_TRUE(reloaded.Load(sourcePath));
    EXPECT_EQ(reloaded.GetDocument().GetDocumentId(), documentId);
    ASSERT_NE(reloaded.FindNode(childGuid), nullptr);

    NLS::UI::UIDocument runtimeDocument;
    std::vector<NLS::UI::UIDocumentDiagnostic> diagnostics;
    EXPECT_TRUE(reloaded.BuildRuntimeDocument(runtimeDocument, &diagnostics));
    EXPECT_TRUE(diagnostics.empty());
}

TEST(UIDocumentDesignerModelTests, LargeSnapshotUsesGlobalUndoRedoAndClearAllReleasesBlob)
{
    using NLS::Editor::UIDocumentDesignerModel;
    using NLS::Editor::UndoBlobStoreOptions;
    using NLS::Editor::UndoClearReason;

    ScopedUIDocumentTestDirectory directory;
    ScopedEditorUndoService undo;
    ASSERT_TRUE(undo.Get().ConfigureBlobStore(directory.GetPath() / "Library/Editor/UndoBlobs").Succeeded());
    const auto blobStore = undo.Get().GetSnapshotBlobStore();
    ASSERT_NE(blobStore, nullptr);

    const auto sourcePath = directory.Write(
        "Assets/UI/Hud.ui",
        UIDocumentDesignerModel::CreateDocumentSource("Hud"));

    UIDocumentDesignerModel model;
    ASSERT_TRUE(model.Load(sourcePath));
    const auto rootGuid = model.GetRootGuid();
    ASSERT_TRUE(model.AddChild(rootGuid, "Text"));
    const auto textGuid = model.GetSelectedNodeGuid();
    const auto beforeText = model.FindNode(textGuid)->text;

    const auto spillThreshold = UndoBlobStoreOptions {}.spillThresholdBytes;
    const std::string afterText = "First line\nSecond line\r\n\"quoted\" \\ path\t" +
        std::string(spillThreshold + 4096u, 'x');
    ASSERT_TRUE(model.SetNodeText(textGuid, afterText));

    const auto retained = blobStore->GetStatistics();
    EXPECT_GE(retained.blobCount, 1u);
    EXPECT_GE(retained.totalReferenceCount, 1u);
    EXPECT_GT(retained.referencedByteCount, spillThreshold);
    EXPECT_GT(undo.Get().GetHistoryState().retainedBlobBytes, spillThreshold);

    ASSERT_TRUE(undo.Get().RequestUndo().Succeeded());
    EXPECT_EQ(model.FindNode(textGuid)->text, beforeText);
    ASSERT_TRUE(undo.Get().RequestRedo().Succeeded());
    EXPECT_EQ(model.FindNode(textGuid)->text, afterText);

    undo.Get().ClearAll(UndoClearReason::UserRequested);
    EXPECT_EQ(undo.Get().GetTransactionCount(), 0u);
    EXPECT_EQ(undo.Get().GetCursor(), 0u);
    EXPECT_EQ(undo.Get().GetHistoryState().retainedBlobBytes, 0u);

    const auto cleaned = blobStore->GetStatistics();
    EXPECT_EQ(cleaned.blobCount, 0u);
    EXPECT_EQ(cleaned.referencedBlobCount, 0u);
    EXPECT_EQ(cleaned.totalReferenceCount, 0u);
    EXPECT_EQ(cleaned.storedByteCount, 0u);
}

TEST(UIDocumentDesignerModelTests, MergedLargeSnapshotsKeepBlobBudgetAndReleaseSupersededPayload)
{
    using NLS::Editor::UIDocumentDesignerModel;
    using NLS::Editor::UndoBlobStoreOptions;
    using NLS::Editor::UndoClearReason;

    ScopedUIDocumentTestDirectory directory;
    ScopedEditorUndoService undo;
    ASSERT_TRUE(undo.Get().ConfigureBlobStore(directory.GetPath() / "Library/Editor/UndoBlobs").Succeeded());
    const auto blobStore = undo.Get().GetSnapshotBlobStore();
    ASSERT_NE(blobStore, nullptr);

    const auto sourcePath = directory.Write(
        "Assets/UI/Hud.ui",
        UIDocumentDesignerModel::CreateDocumentSource("Hud"));

    UIDocumentDesignerModel model;
    ASSERT_TRUE(model.Load(sourcePath));
    const auto rootGuid = model.GetRootGuid();
    ASSERT_TRUE(model.AddChild(rootGuid, "Text"));
    const auto textGuid = model.GetSelectedNodeGuid();
    const auto beforeText = model.FindNode(textGuid)->text;
    undo.Get().ClearAll(UndoClearReason::UserRequested);

    const auto spillThreshold = UndoBlobStoreOptions {}.spillThresholdBytes;
    const std::string firstText(spillThreshold + 4096u, 'a');
    const std::string finalText(spillThreshold + 8192u, 'b');
    ASSERT_TRUE(model.SetNodeText(textGuid, firstText));
    ASSERT_TRUE(model.SetNodeText(textGuid, finalText));

    ASSERT_EQ(undo.Get().GetTransactionCount(), 1u);
    const auto history = undo.Get().GetHistoryState();
    const auto storage = blobStore->GetStatistics();
    EXPECT_EQ(storage.blobCount, 1u);
    EXPECT_EQ(storage.referencedBlobCount, 1u);
    EXPECT_EQ(storage.totalReferenceCount, 1u);
    EXPECT_EQ(history.retainedBlobBytes, storage.logicalRetainedByteCount);

    ASSERT_TRUE(undo.Get().RequestUndo().Succeeded());
    EXPECT_EQ(model.FindNode(textGuid)->text, beforeText);
    ASSERT_TRUE(undo.Get().RequestRedo().Succeeded());
    EXPECT_EQ(model.FindNode(textGuid)->text, finalText);
}

TEST(UIDocumentDesignerModelTests, GlobalHistoryUsesScopeSavePointsAndReloadInvalidation)
{
    using NLS::Editor::UIDocumentDesignerModel;

    ScopedUIDocumentTestDirectory directory;
    ScopedEditorUndoService undo;
    const auto sourcePath = directory.Write(
        "Assets/UI/Hud.ui",
        UIDocumentDesignerModel::CreateDocumentSource("Hud"));

    UIDocumentDesignerModel model;
    ASSERT_TRUE(model.Load(sourcePath));
    const auto rootGuid = model.GetRootGuid();
    const auto originalScope = model.GetUndoScope();

    ASSERT_TRUE(model.SetNodeName(rootGuid, "Updated Hud"));
    EXPECT_TRUE(undo.Get().CanUndo());
    EXPECT_TRUE(model.IsDirty());
    ASSERT_TRUE(model.Save());
    EXPECT_FALSE(model.IsDirty());
    EXPECT_FALSE(undo.Get().GetScopeState(originalScope).IsDirty());

    ASSERT_TRUE(undo.Get().RequestUndo().Succeeded());
    EXPECT_TRUE(model.IsDirty());
    ASSERT_TRUE(undo.Get().RequestRedo().Succeeded());
    EXPECT_FALSE(model.IsDirty());

    ASSERT_TRUE(model.Reload());
    EXPECT_NE(model.GetUndoScope().generation, originalScope.generation);
    EXPECT_FALSE(undo.Get().CanUndo());
    EXPECT_FALSE(model.IsDirty());
}

TEST(UIDocumentDesignerModelTests, ActiveDesignerEditIsCancelledBeforeGlobalHistoryMoves)
{
    using NLS::Editor::UIDocumentDesignerModel;

    ScopedUIDocumentTestDirectory directory;
    ScopedEditorUndoService undo;
    const auto sourcePath = directory.Write(
        "Assets/UI/Hud.ui",
        UIDocumentDesignerModel::CreateDocumentSource("Hud"));

    UIDocumentDesignerModel model;
    ASSERT_TRUE(model.Load(sourcePath));
    const auto rootGuid = model.GetRootGuid();
    const auto originalName = model.GetDocument().GetRoot()->name;

    model.BeginTransaction("Rename UI Element");
    ASSERT_TRUE(model.SetNodeName(rootGuid, "Previewed Name", false));
    EXPECT_EQ(model.FindNode(rootGuid)->name, "Previewed Name");

    ASSERT_TRUE(undo.Get().RequestUndo().Succeeded());
    EXPECT_EQ(model.FindNode(rootGuid)->name, originalName);
    EXPECT_FALSE(model.IsDirty());

    model.EndTransaction();
    EXPECT_FALSE(undo.Get().CanUndo());
}

TEST(UIDocumentDesignerModelTests, TransactionBatchesMultiplePreviewUpdatesIntoOneGlobalCommand)
{
    using NLS::Editor::UIDocumentDesignerModel;

    ScopedUIDocumentTestDirectory directory;
    ScopedEditorUndoService undo;
    const auto sourcePath = directory.Write(
        "Assets/UI/Hud.ui",
        UIDocumentDesignerModel::CreateDocumentSource("Hud"));

    UIDocumentDesignerModel model;
    ASSERT_TRUE(model.Load(sourcePath));
    const auto rootGuid = model.GetRootGuid();
    const auto before = NLS::UI::VisualTreeAssetCodec::Encode(model.GetDocument());

    model.BeginTransaction("Edit HUD");
    ASSERT_TRUE(model.SetNodeName(rootGuid, "Edited HUD", false));
    ASSERT_TRUE(model.SetNodeLayoutSize(rootGuid, 320.0f, 180.0f, false));
    EXPECT_TRUE(undo.Get().HasActiveEditSession());
    model.EndTransaction();

    EXPECT_FALSE(undo.Get().HasActiveEditSession());
    ASSERT_EQ(undo.Get().GetTransactionCount(), 1u);
    EXPECT_EQ(model.FindNode(rootGuid)->name, "Edited HUD");
    EXPECT_FLOAT_EQ(model.FindNode(rootGuid)->layout.size.x, 320.0f);
    EXPECT_FLOAT_EQ(model.FindNode(rootGuid)->layout.size.y, 180.0f);

    ASSERT_TRUE(undo.Get().RequestUndo().Succeeded());
    EXPECT_EQ(NLS::UI::VisualTreeAssetCodec::Encode(model.GetDocument()), before);

    ASSERT_TRUE(undo.Get().RequestRedo().Succeeded());
    EXPECT_EQ(model.FindNode(rootGuid)->name, "Edited HUD");
    EXPECT_FLOAT_EQ(model.FindNode(rootGuid)->layout.size.x, 320.0f);
    EXPECT_FLOAT_EQ(model.FindNode(rootGuid)->layout.size.y, 180.0f);
}

TEST(UIDocumentDesignerModelTests, GlobalUndoRejectionsRestoreDocumentSelectionAndDirtyState)
{
    using NLS::Editor::UIDocumentDesignerModel;
    using NLS::Editor::UndoFreezeReason;

    ScopedUIDocumentTestDirectory directory;
    ScopedEditorUndoService undo;
    const auto sourcePath = directory.Write(
        "Assets/UI/Hud.ui",
        UIDocumentDesignerModel::CreateDocumentSource("Hud"));

    UIDocumentDesignerModel model;
    ASSERT_TRUE(model.Load(sourcePath));
    const auto rootGuid = model.GetRootGuid();
    ASSERT_TRUE(model.AddChild(rootGuid, "Button"));
    const auto childGuid = model.GetSelectedNodeGuid();
    ASSERT_TRUE(model.Save());
    const auto historyCount = undo.Get().GetTransactionCount();

    const auto expectRestored = [&]
    {
        EXPECT_NE(model.FindNode(childGuid), nullptr);
        EXPECT_EQ(model.GetSelectedNodeGuid(), childGuid);
        EXPECT_FALSE(model.IsDirty());
        EXPECT_EQ(undo.Get().GetTransactionCount(), historyCount);
        EXPECT_FALSE(undo.Get().HasActiveEditSession());
    };

    // BeginEditSession rejected.
    undo.Get().Freeze(UndoFreezeReason::User);
    model.BeginTransaction("Delete UI Element");
    EXPECT_FALSE(model.RemoveNode(childGuid));
    expectRestored();
    model.EndTransaction();
    undo.Get().Unfreeze(UndoFreezeReason::User);

    // PreviewEditSession rejected after the model has applied its first value.
    model.BeginTransaction("Delete UI Element");
    ASSERT_TRUE(undo.Get().HasActiveEditSession());
    undo.Get().Freeze(UndoFreezeReason::User);
    EXPECT_FALSE(model.RemoveNode(childGuid));
    expectRestored();
    model.EndTransaction();
    undo.Get().Unfreeze(UndoFreezeReason::User);

    // CommitEditSession rejected after a successful preview.
    model.BeginTransaction("Delete UI Element");
    ASSERT_TRUE(model.RemoveNode(childGuid));
    undo.Get().Freeze(UndoFreezeReason::User);
    model.EndTransaction();
    expectRestored();
    undo.Get().Unfreeze(UndoFreezeReason::User);

    // RecordApplied rejected for a discrete edit outside a transaction.
    undo.Get().Freeze(UndoFreezeReason::User);
    EXPECT_FALSE(model.RemoveNode(childGuid));
    expectRestored();
    undo.Get().Unfreeze(UndoFreezeReason::User);
}

TEST(UIDocumentDesignerModelTests, IsolatedModelRejectsMutationsWhenUndoServiceIsAbsent)
{
    using NLS::Editor::UIDocumentDesignerModel;

    NLS::Core::ServiceLocator::Remove<NLS::Editor::EditorUndoService>();
    ScopedUIDocumentTestDirectory directory;
    const auto sourcePath = directory.Write(
        "Assets/UI/Hud.ui",
        UIDocumentDesignerModel::CreateDocumentSource("Hud"));

    UIDocumentDesignerModel model;
    ASSERT_TRUE(model.Load(sourcePath));
    const auto rootGuid = model.GetRootGuid();
    const auto documentBefore = NLS::UI::VisualTreeAssetCodec::Encode(model.GetDocument());
    const auto selectionBefore = model.GetSelectedNodeGuid();
    const auto revisionBefore = model.GetDocumentRevision();

    const auto expectRestored = [&]
    {
        EXPECT_EQ(NLS::UI::VisualTreeAssetCodec::Encode(model.GetDocument()), documentBefore);
        EXPECT_EQ(model.GetSelectedNodeGuid(), selectionBefore);
        EXPECT_EQ(model.GetDocumentRevision(), revisionBefore);
        EXPECT_FALSE(model.IsDirty());
    };

    EXPECT_FALSE(model.SetNodeName(rootGuid, "Rejected discrete edit"));
    expectRestored();

    EXPECT_FALSE(model.AddChild(rootGuid, "Text"));
    expectRestored();

    model.BeginTransaction("Rejected preview edit");
    EXPECT_FALSE(model.SetNodeName(rootGuid, "Rejected preview edit", false));
    model.EndTransaction();
    expectRestored();
}

TEST(UIDocumentDesignerModelTests, LoadNormalizesMissingIdentifiersBeforeSaving)
{
    ScopedUIDocumentTestDirectory directory;
    const auto sourcePath = directory.Write(
        "Assets/UI/Legacy.ui",
        R"xml(<VisualElement><Label text="Hello" /></VisualElement>)xml");

    NLS::Editor::UIDocumentDesignerModel model;
    ASSERT_TRUE(model.Load(sourcePath));
    EXPECT_TRUE(model.IsDirty());
    EXPECT_TRUE(model.GetDocument().GetDocumentId().IsValid());
    EXPECT_TRUE(model.GetDocument().GetRoot()->nodeGuid.IsValid());
    ASSERT_TRUE(model.Save());

    std::vector<NLS::UI::UIDocumentDiagnostic> diagnostics;
    EXPECT_TRUE(NLS::UI::UIDocument::LoadFromFile(sourcePath, &diagnostics).has_value());
    EXPECT_TRUE(diagnostics.empty());
}

TEST(UIDocumentDesignerModelTests, CanvasResolvedLoadKeepsLogicalDocumentReference)
{
    ScopedUIDocumentTestDirectory directory;
    const auto sourcePath = directory.Write(
        "Assets/UI/Hud.ui",
        R"xml(<?visual-tree-asset version="1" document-id="11111111-1111-4111-8111-111111111111"?>
<VisualElement name="Root" />)xml");

    NLS::Engine::UICanvasComponent canvas;
    canvas.SetDocumentPath("Assets/UI/Hud.ui");
    EXPECT_EQ(canvas.GetDocumentPath(), "Assets/UI/Hud.ui");

    std::vector<NLS::UI::UIDocumentDiagnostic> diagnostics;
    ASSERT_TRUE(canvas.LoadDocumentResolvedPath(sourcePath.string(), &diagnostics));
    EXPECT_TRUE(diagnostics.empty());
    EXPECT_EQ(canvas.GetDocumentPath(), "Assets/UI/Hud.ui");
    EXPECT_NE(canvas.GetDocument(), nullptr);
}

TEST(UIDocumentDesignerModelTests, CanvasDocumentReferenceAssignmentIsAtomicOnParseFailure)
{
    ScopedUIDocumentTestDirectory directory;
    const auto validPath = directory.Write(
        "Assets/UI/Hud.ui",
        R"xml(<?visual-tree-asset version="1" document-id="11111111-1111-4111-8111-111111111111"?>
<VisualElement name="Root" />)xml");
    const auto invalidPath = directory.Write("Assets/UI/Broken.ui", "{}");
    NLS::Engine::UICanvasComponent canvas;
    const auto validReference = NLS::UI::UIDocumentReference(
        NLS::Core::AssetId(NLS::Guid::Parse("0f3f794e-7578-4bcb-92cb-b3afb43ee861")),
        "Assets/UI/Hud.ui");
    ASSERT_TRUE(canvas.LoadDocumentResolvedPathAsReference(validPath.string(), validReference));
    ASSERT_NE(canvas.GetDocument(), nullptr);
    const auto* originalDocument = canvas.GetDocument();

    const auto invalidReference = NLS::UI::UIDocumentReference(
        NLS::Core::AssetId(NLS::Guid::Parse("861b35f8-3170-4d0b-9fdb-111b8e089a3d")),
        "Assets/UI/Broken.ui");
    EXPECT_FALSE(canvas.LoadDocumentResolvedPathAsReference(invalidPath.string(), invalidReference));
    EXPECT_EQ(canvas.GetDocumentPath(), "Assets/UI/Hud.ui");
    EXPECT_EQ(canvas.GetDocumentReference(), validReference);
    EXPECT_EQ(canvas.GetDocument(), originalDocument);
}

TEST(UIDocumentDesignerModelTests, PropertyApiValidatesNormalizesAndUndoes)
{
    using NLS::Editor::UIDocumentDesignerModel;

    ScopedUIDocumentTestDirectory directory;
    ScopedEditorUndoService undo;
    const auto sourcePath = directory.Write(
        "Assets/UI/Hud.ui",
        UIDocumentDesignerModel::CreateDocumentSource("Hud"));

    UIDocumentDesignerModel model;
    ASSERT_TRUE(model.Load(sourcePath));
    const auto rootGuid = model.GetRootGuid();

    EXPECT_FALSE(model.SetNodeProperty(rootGuid, "layout.bogus", 1.0f));
    EXPECT_FALSE(model.SetNodeProperty(rootGuid, "layout.anchorMin", 0.25f));
    EXPECT_FALSE(model.SetNodeProperty(rootGuid, "layout.mode", std::string("Bogus")));

    ASSERT_TRUE(model.SetNodeProperty(
        rootGuid,
        "layout.anchorMin",
        (NLS::Maths::Vector2{0.25f, 0.75f})));
    const auto anchor = model.GetNodeProperty(rootGuid, "layout.anchorMin");
    ASSERT_TRUE(anchor.has_value());
    EXPECT_FLOAT_EQ(std::get<NLS::Maths::Vector2>(*anchor).x, 0.25f);
    EXPECT_FLOAT_EQ(std::get<NLS::Maths::Vector2>(*anchor).y, 0.75f);

    ASSERT_TRUE(model.SetNodeProperty(rootGuid, "style.opacity", 4.0f));
    ASSERT_TRUE(model.GetNodeProperty(rootGuid, "style.opacity").has_value());
    EXPECT_FLOAT_EQ(std::get<float>(*model.GetNodeProperty(rootGuid, "style.opacity")), 1.0f);

    ASSERT_TRUE(model.SetNodeProperty(rootGuid, "layout.mode", std::string("Grid")));
    EXPECT_EQ(
        std::get<std::string>(*model.GetNodeProperty(rootGuid, "layout.mode")),
        "Grid");

    ASSERT_TRUE(undo.Get().RequestUndo().Succeeded());
    EXPECT_EQ(
        std::get<std::string>(*model.GetNodeProperty(rootGuid, "layout.mode")),
        "Overlay");
    ASSERT_TRUE(undo.Get().RequestUndo().Succeeded());
    EXPECT_FALSE(model.GetNodeProperty(rootGuid, "style.opacity").has_value());
    ASSERT_TRUE(undo.Get().RequestUndo().Succeeded());
    EXPECT_FALSE(model.GetNodeProperty(rootGuid, "layout.anchorMin").has_value());
}

TEST(UIDocumentDesignerModelTests, DuplicateNodeCreatesFreshIdentifiersAndUndoRemovesCopy)
{
    using NLS::Editor::UIDocumentDesignerModel;

    ScopedUIDocumentTestDirectory directory;
    ScopedEditorUndoService undo;
    const auto sourcePath = directory.Write(
        "Assets/UI/Hud.ui",
        UIDocumentDesignerModel::CreateDocumentSource("Hud"));

    UIDocumentDesignerModel model;
    ASSERT_TRUE(model.Load(sourcePath));
    const auto rootGuid = model.GetRootGuid();
    ASSERT_TRUE(model.AddChild(rootGuid, "Text"));
    const auto sourceGuid = model.GetSelectedNodeGuid();
    ASSERT_TRUE(model.SetNodeName(sourceGuid, "Title"));
    ASSERT_EQ(model.GetChildCount(rootGuid), 1u);

    ASSERT_TRUE(model.DuplicateNode(sourceGuid));
    const auto copyGuid = model.GetSelectedNodeGuid();
    EXPECT_NE(copyGuid, sourceGuid);
    EXPECT_EQ(model.GetChildCount(rootGuid), 2u);
    EXPECT_EQ(model.FindNode(copyGuid)->name, "Title");

    std::string parentGuid;
    size_t index = 0u;
    ASSERT_TRUE(model.TryGetNodeLocation(copyGuid, parentGuid, index));
    EXPECT_EQ(parentGuid, rootGuid);
    EXPECT_EQ(index, 1u);
    EXPECT_FALSE(model.DuplicateNode(rootGuid));

    ASSERT_TRUE(undo.Get().RequestUndo().Succeeded());
    EXPECT_EQ(model.GetChildCount(rootGuid), 1u);
    EXPECT_EQ(model.FindNode(copyGuid), nullptr);
}

TEST(UIDocumentDesignerModelTests, MoveNodeRejectsCyclesAndReordersSiblings)
{
    using NLS::Editor::UIDocumentDesignerModel;

    ScopedUIDocumentTestDirectory directory;
    ScopedEditorUndoService undo;
    const auto sourcePath = directory.Write(
        "Assets/UI/Hud.ui",
        UIDocumentDesignerModel::CreateDocumentSource("Hud"));

    UIDocumentDesignerModel model;
    ASSERT_TRUE(model.Load(sourcePath));
    const auto rootGuid = model.GetRootGuid();
    ASSERT_TRUE(model.AddChild(rootGuid, "Panel"));
    const auto panelGuid = model.GetSelectedNodeGuid();
    ASSERT_TRUE(model.AddChild(panelGuid, "Text"));
    const auto textGuid = model.GetSelectedNodeGuid();

    EXPECT_FALSE(model.MoveNode(panelGuid, textGuid, 0u));
    EXPECT_EQ(model.GetNodeParentGuid(textGuid), panelGuid);
    EXPECT_FALSE(model.MoveNode(rootGuid, panelGuid, 0u));

    ASSERT_TRUE(model.MoveNode(textGuid, rootGuid, 0u));
    EXPECT_EQ(model.GetNodeParentGuid(textGuid), rootGuid);
    const auto& children = model.GetDocument().GetRoot()->children;
    ASSERT_EQ(children.size(), 2u);
    EXPECT_EQ(children[0]->nodeGuid.ToString(), textGuid);

    ASSERT_TRUE(undo.Get().RequestUndo().Succeeded());
    EXPECT_EQ(model.GetNodeParentGuid(textGuid), panelGuid);
}

TEST(UIDocumentDesignerModelTests, MultiSelectionPropertyEditsBatchIntoOneCommand)
{
    using NLS::Editor::UIDocumentDesignerModel;

    ScopedUIDocumentTestDirectory directory;
    ScopedEditorUndoService undo;
    const auto sourcePath = directory.Write(
        "Assets/UI/Hud.ui",
        UIDocumentDesignerModel::CreateDocumentSource("Hud"));

    UIDocumentDesignerModel model;
    ASSERT_TRUE(model.Load(sourcePath));
    const auto rootGuid = model.GetRootGuid();
    ASSERT_TRUE(model.AddChild(rootGuid, "Text"));
    const auto firstGuid = model.GetSelectedNodeGuid();
    ASSERT_TRUE(model.AddChild(rootGuid, "Text"));
    const auto secondGuid = model.GetSelectedNodeGuid();

    model.SetSelection({ firstGuid, secondGuid });
    ASSERT_EQ(model.GetSelectedNodes().size(), 2u);
    const auto historyBefore = undo.Get().GetTransactionCount();

    ASSERT_TRUE(model.SetNodePropertyOnSelection(
        "layout.size",
        NLS::Maths::Vector2{40.0f, 20.0f},
        true,
        "Edit UI Size"));
    EXPECT_EQ(undo.Get().GetTransactionCount(), historyBefore + 1u);
    EXPECT_FLOAT_EQ(
        std::get<NLS::Maths::Vector2>(*model.GetNodeProperty(firstGuid, "layout.size")).x,
        40.0f);
    EXPECT_FLOAT_EQ(
        std::get<NLS::Maths::Vector2>(*model.GetNodeProperty(secondGuid, "layout.size")).x,
        40.0f);

    ASSERT_TRUE(undo.Get().RequestUndo().Succeeded());
    EXPECT_FLOAT_EQ(
        std::get<NLS::Maths::Vector2>(*model.GetNodeProperty(firstGuid, "layout.size")).x,
        160.0f);
    EXPECT_FLOAT_EQ(
        std::get<NLS::Maths::Vector2>(*model.GetNodeProperty(secondGuid, "layout.size")).x,
        160.0f);
}

TEST(UIDocumentDesignerModelTests, DiagnosticPathsMapBackToNodes)
{
    using NLS::Editor::UIDocumentDesignerModel;

    ScopedUIDocumentTestDirectory directory;
    ScopedEditorUndoService undo;
    const auto sourcePath = directory.Write(
        "Assets/UI/Hud.ui",
        UIDocumentDesignerModel::CreateDocumentSource("Hud"));

    UIDocumentDesignerModel model;
    ASSERT_TRUE(model.Load(sourcePath));
    const auto rootGuid = model.GetRootGuid();
    ASSERT_TRUE(model.AddChild(rootGuid, "Panel"));
    const auto panelGuid = model.GetSelectedNodeGuid();
    ASSERT_TRUE(model.AddChild(panelGuid, "Text"));
    const auto textGuid = model.GetSelectedNodeGuid();

    const auto path = model.BuildDiagnosticPath(textGuid);
    EXPECT_EQ(path, "$.root.children[0].children[0]");

    const auto* node = model.FindNodeByDiagnosticPath(path);
    ASSERT_NE(node, nullptr);
    EXPECT_EQ(node->nodeGuid.ToString(), textGuid);

    const auto* field = model.FindNodeByDiagnosticPath(path + ".layout.size");
    ASSERT_NE(field, nullptr);
    EXPECT_EQ(field->nodeGuid.ToString(), textGuid);
    EXPECT_EQ(model.FindNodeByDiagnosticPath("$.version"), nullptr);
}

TEST(UIDocumentDesignerModelTests, CancelTransactionRestoresDocumentSelectionAndHistory)
{
    using NLS::Editor::UIDocumentDesignerModel;

    ScopedUIDocumentTestDirectory directory;
    ScopedEditorUndoService undo;
    const auto sourcePath = directory.Write(
        "Assets/UI/Hud.ui",
        UIDocumentDesignerModel::CreateDocumentSource("Hud"));

    UIDocumentDesignerModel model;
    ASSERT_TRUE(model.Load(sourcePath));
    const auto rootGuid = model.GetRootGuid();
    ASSERT_TRUE(model.AddChild(rootGuid, "Button"));
    const auto childGuid = model.GetSelectedNodeGuid();
    const auto documentBefore = NLS::UI::VisualTreeAssetCodec::Encode(model.GetDocument());
    const auto historyBefore = undo.Get().GetTransactionCount();

    model.BeginTransaction("Edit UI Element");
    ASSERT_TRUE(model.SetNodeName(childGuid, "Renamed", false));
    ASSERT_TRUE(model.SetNodeLayoutSize(childGuid, 10.0f, 10.0f, false));
    ASSERT_TRUE(model.HasActiveTransaction());
    model.CancelTransaction();

    EXPECT_EQ(NLS::UI::VisualTreeAssetCodec::Encode(model.GetDocument()), documentBefore);
    EXPECT_EQ(model.GetSelectedNodeGuid(), childGuid);
    EXPECT_EQ(undo.Get().GetTransactionCount(), historyBefore);
    EXPECT_FALSE(model.HasActiveTransaction());
}

TEST(UIDocumentDesignerModelTests, AddChildAtPastesAndVisibilityUseOneCommandEach)
{
    using NLS::Editor::UIDocumentDesignerModel;

    ScopedUIDocumentTestDirectory directory;
    ScopedEditorUndoService undo;
    const auto sourcePath = directory.Write(
        "Assets/UI/Hud.ui",
        UIDocumentDesignerModel::CreateDocumentSource("Hud"));

    UIDocumentDesignerModel model;
    ASSERT_TRUE(model.Load(sourcePath));
    const auto rootGuid = model.GetRootGuid();

    ASSERT_TRUE(model.AddChildAt(rootGuid, "Image", 64.0f, 32.0f));
    const auto placedGuid = model.GetSelectedNodeGuid();
    const auto offset = model.GetNodeProperty(placedGuid, "layout.offsetMin");
    ASSERT_TRUE(offset.has_value());
    EXPECT_FLOAT_EQ(std::get<NLS::Maths::Vector2>(*offset).x, 64.0f);
    EXPECT_FLOAT_EQ(std::get<NLS::Maths::Vector2>(*offset).y, 32.0f);

    ASSERT_TRUE(model.SetNodeVisible(placedGuid, false));
    ASSERT_TRUE(model.GetNodeProperty(placedGuid, "style.visible").has_value());
    EXPECT_FALSE(std::get<bool>(*model.GetNodeProperty(placedGuid, "style.visible")));
    EXPECT_FALSE(model.SetNodeVisible(placedGuid, false));
    ASSERT_TRUE(undo.Get().RequestUndo().Succeeded());
    EXPECT_FALSE(model.GetNodeProperty(placedGuid, "style.visible").has_value());

    const auto serialized = model.SerializeNode(placedGuid);
    ASSERT_FALSE(serialized.empty());
    ASSERT_TRUE(model.PasteNode(rootGuid, 0u, serialized));
    const auto pastedGuid = model.GetSelectedNodeGuid();
    EXPECT_NE(pastedGuid, placedGuid);
    EXPECT_EQ(model.GetChildCount(rootGuid), 2u);
    std::string parentGuid;
    size_t index = 99u;
    ASSERT_TRUE(model.TryGetNodeLocation(pastedGuid, parentGuid, index));
    EXPECT_EQ(parentGuid, rootGuid);
    EXPECT_EQ(index, 0u);
    EXPECT_FALSE(model.PasteNode(rootGuid, 0u, "{}"));
}

TEST(UIDocumentDesignerModelTests, KeepsTemplateInstancesSeparateFromThePreview)
{
    using NLS::Editor::UIDocumentDesignerModel;
    ScopedUIDocumentTestDirectory directory;
    ScopedEditorUndoService undo;
    directory.Write("Assets/UI/Templates/Card.nxml", R"xml(<VisualElement name="CardRoot">
  <template src="Controls/Action.nxml" name="Action" text="Nested override" />
</VisualElement>)xml");
    directory.Write("Assets/UI/Templates/Controls/Action.nxml", "<Button text=\"Template text\" />");
    const auto path = directory.Write("Assets/UI/Hud.nxml", R"xml(
<VisualElement name="Root">
    <template src="Templates/Card.nxml" name="First" />
    <template src="Templates/Card.nxml" name="Second" />
</VisualElement>)xml");

    UIDocumentDesignerModel model;
    ASSERT_TRUE(model.Load(path));
    const auto rootGuid = model.GetRootGuid();
    ASSERT_EQ(model.GetChildCount(rootGuid), 2u);
    const auto firstGuid = model.GetDocument().GetRoot()->children[0]->nodeGuid;
    ASSERT_TRUE(firstGuid.IsValid());
    EXPECT_TRUE(model.GetDocument().GetRoot()->children[0]->children.empty());

    NLS::UI::UIDocument preview;
    ASSERT_TRUE(model.BuildRuntimeDocument(preview));
    const auto& instances = preview.GetAsset()->GetRoot()->children;
    ASSERT_EQ(instances.size(), 2u);
    ASSERT_EQ(instances[0]->children.size(), 1u);
    ASSERT_EQ(instances[1]->children.size(), 1u);
    const auto& firstCard = *instances[0]->children[0];
    const auto& secondCard = *instances[1]->children[0];
    ASSERT_EQ(firstCard.children.size(), 1u);
    ASSERT_EQ(secondCard.children.size(), 1u);
    ASSERT_EQ(firstCard.children[0]->children.size(), 1u);
    ASSERT_EQ(secondCard.children[0]->children.size(), 1u);
    const auto& firstAction = *firstCard.children[0]->children[0];
    const auto& secondAction = *secondCard.children[0]->children[0];
    EXPECT_EQ(firstAction.text, "Nested override");
    EXPECT_EQ(secondAction.text, "Nested override");
    EXPECT_NE(firstAction.nodeGuid, secondAction.nodeGuid);

    ASSERT_TRUE(model.SetNodeName(firstGuid.ToString(), "Renamed"));
    ASSERT_TRUE(model.SetNodeText(firstGuid.ToString(), "Edited instance"));
    ASSERT_TRUE(model.SetNodeVector2(firstGuid.ToString(), "layout.size", 128.0f, 24.0f));
    ASSERT_TRUE(model.Save());
    ASSERT_TRUE(model.Reload());
    auto reloadedDocument = NLS::UI::UIDocument::LoadFromFile(path);
    ASSERT_TRUE(reloadedDocument.has_value());
    ASSERT_NE(reloadedDocument->GetAsset(), nullptr);
    ASSERT_NE(reloadedDocument->GetAsset()->GetRoot(), nullptr);
    const auto& reloaded = reloadedDocument->GetAsset()->GetRoot()->children;
    ASSERT_EQ(reloaded.size(), 2u);
    ASSERT_EQ(model.GetChildCount(rootGuid), 2u);
    const auto* first = model.FindNode(firstGuid.ToString());
    ASSERT_NE(first, nullptr);
    EXPECT_EQ(first->name, "Renamed");
    EXPECT_EQ(first->templateSource, "Templates/Card.nxml");
    EXPECT_TRUE(first->children.empty());
    EXPECT_EQ(first->text, "Edited instance");
    EXPECT_FLOAT_EQ(first->layout.size.x, 128.0f);
    ASSERT_TRUE(model.BuildRuntimeDocument(preview));
    const auto& reloadedCard = *reloaded[0]->children[0];
    EXPECT_EQ(reloadedCard.text, "Edited instance");
    EXPECT_FLOAT_EQ(reloadedCard.layout.size.x, 128.0f);
    ASSERT_EQ(reloadedCard.children.size(), 1u);
    ASSERT_EQ(reloadedCard.children[0]->children.size(), 1u);
    EXPECT_EQ(reloadedCard.children[0]->children[0]->text, "Nested override");
    ASSERT_EQ(reloaded[1]->children.size(), 1u);
    EXPECT_TRUE(reloaded[1]->children[0]->text.empty());
    EXPECT_EQ(reloaded[1]->children[0]->children[0]->children[0]->text, "Nested override");
}

TEST(UIDocumentDesignerModelTests, PreservesPreciseEditsThroughUndoAndNxmlSave)
{
    using NLS::Editor::UIDocumentDesignerModel;
    ScopedUIDocumentTestDirectory directory;
    ScopedEditorUndoService undo;
    const auto path = directory.Write("Assets/UI/Hud.nxml", UIDocumentDesignerModel::CreateDocumentSource("HUD"));
    UIDocumentDesignerModel model;
    ASSERT_TRUE(model.Load(path));
    ASSERT_TRUE(model.AddChildAt(model.GetRootGuid(), "Text", 12.5f, 1.25e-10f));
    const auto guid = model.GetSelectedNodeGuid();
    const std::string text = "001\n\"<&\\path\r\nfalse";
    const NLS::Maths::Color color{0.1234567f, 0.17f, 0.31f, 0.5f};
    ASSERT_TRUE(model.SetNodeText(guid, text));
    ASSERT_TRUE(model.SetNodeProperty(guid, "style.color", color));
    ASSERT_TRUE(model.SetNodeProperty(guid, "layout.align", std::string("Center")));
    ASSERT_TRUE(model.SetNodeBool(guid, "requiresRenderTarget", true));
    ASSERT_TRUE(undo.Get().RequestUndo().Succeeded());
    ASSERT_TRUE(undo.Get().RequestRedo().Succeeded());
    ASSERT_TRUE(model.Save());
    ASSERT_TRUE(model.Reload());
    const auto* node = model.FindNode(guid);
    ASSERT_NE(node, nullptr);
    EXPECT_EQ(node->text, text);
    EXPECT_EQ(node->style.color.r, color.r);
    EXPECT_EQ(node->layout.offsetMin.x, 12.5f);
    EXPECT_EQ(node->layout.offsetMin.y, 1.25e-10f);
    EXPECT_EQ(node->layout.align, NLS::UI::UIAlign::Center);
    EXPECT_TRUE(node->requiresRenderTarget);
}
