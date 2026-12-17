#include <gtest/gtest.h>

#include "VFX/Editor/VfxDocument.h"
#include "VFX/Editor/VfxLibraryDocument.h"
#include <VFX/Authoring/VfxLibrary.h>

namespace
{
namespace Editor = NLS::Editor;
namespace VFX = NLS::VFX;

TEST(VfxDocumentIdentity, EditUndoAndRedoKeepTheWorkingSystem)
{
    Editor::EditorUndoService undo;
    Editor::VfxDocument document(&undo);
    const auto* working = &document.Asset();
    const auto originalName = working->name;
    ASSERT_FALSE(working->emitters.empty());

    VFX::System edit;
    edit.CopyAuthoringStateFrom(*working);
    edit.name = "Renamed system";
    edit.emitters.front().enabled = false;
    EXPECT_EQ(working->name, originalName);
    EXPECT_TRUE(working->emitters.front().enabled);

    ASSERT_TRUE(document.Apply(edit, "Edit system")) << document.Error();
    EXPECT_EQ(&document.Asset(), working);
    EXPECT_EQ(working->name, "Renamed system");
    EXPECT_FALSE(working->emitters.front().enabled);
    ASSERT_TRUE(undo.RequestUndo().Succeeded());
    EXPECT_EQ(&document.Asset(), working);
    EXPECT_EQ(working->name, originalName);
    EXPECT_TRUE(working->emitters.front().enabled);
    ASSERT_TRUE(undo.RequestRedo().Succeeded());
    EXPECT_EQ(&document.Asset(), working);
    EXPECT_EQ(working->name, "Renamed system");
    EXPECT_FALSE(working->emitters.front().enabled);
}

TEST(VfxDocumentIdentity, FailedDecodePreservesTheExistingSystem)
{
    auto systemOwner = VFX::CreateSystem(); auto& system = *systemOwner;
    const auto* identity = &system;
    const auto before = VFX::Serialize(system);
    std::string error;
    EXPECT_FALSE(VFX::Deserialize("{", system, error));
    EXPECT_FALSE(error.empty());
    EXPECT_EQ(&system, identity);
    EXPECT_EQ(VFX::Serialize(system), before);
}

TEST(VfxDocumentIdentity, ResolveCopiesUnserializedEditingDataIndependently)
{
    auto sourceOwner = VFX::CreateSystem(); auto& source = *sourceOwner;
    ASSERT_FALSE(source.emitters.empty());
    ASSERT_FALSE(source.emitters.front().stacks.empty());
    source.emitters.front().stacks.front().inheritedId = "transient-stack-id";
    VFX::SourceLibrary library;
    VFX::System resolved;
    std::vector<VFX::SourceDependency> dependencies;
    std::vector<VFX::Issue> issues;
    ASSERT_TRUE(library.Resolve(source, resolved, dependencies, issues));
    ASSERT_FALSE(resolved.emitters.empty());
    ASSERT_FALSE(resolved.emitters.front().stacks.empty());
    EXPECT_EQ(resolved.emitters.front().stacks.front().inheritedId, "transient-stack-id");
    resolved.emitters.front().stacks.front().inheritedId = "changed";
    EXPECT_EQ(source.emitters.front().stacks.front().inheritedId, "transient-stack-id");
}

TEST(VfxDocumentIdentity, LibraryEditsPreserveScriptAndEmitterObjects)
{
    Editor::EditorUndoService undo;
    Editor::VfxLibraryDocument document(&undo);
    const auto* script = &document.Asset().script;
    const auto oldName = script->name;
    Editor::LibraryAsset candidate;
    candidate.CopyAuthoringStateFrom(document.Asset());
    candidate.script.name = "Edited script";
    ASSERT_TRUE(document.Apply(candidate, "Rename script")) << document.Error();
    EXPECT_EQ(&document.Asset().script, script);
    EXPECT_EQ(script->name, "Edited script");
    ASSERT_TRUE(undo.RequestUndo().Succeeded());
    EXPECT_EQ(&document.Asset().script, script);
    EXPECT_EQ(script->name, oldName);
    ASSERT_TRUE(undo.RequestRedo().Succeeded());
    EXPECT_EQ(&document.Asset().script, script);
    EXPECT_EQ(script->name, "Edited script");

    document.New(VFX::AssetKind::Emitter, "Original emitter");
    const auto* emitter = &document.Asset().emitter;
    candidate.CopyAuthoringStateFrom(document.Asset());
    candidate.emitter.name = "Edited emitter";
    ASSERT_TRUE(document.Apply(candidate, "Rename emitter")) << document.Error();
    EXPECT_EQ(&document.Asset().emitter, emitter);
    EXPECT_EQ(emitter->name, "Edited emitter");
    ASSERT_TRUE(undo.RequestUndo().Succeeded());
    EXPECT_EQ(&document.Asset().emitter, emitter);
    EXPECT_EQ(emitter->name, "Original emitter");
}

TEST(VfxDocumentIdentity, SourceLibraryKeepsIndependentImmutableSnapshots)
{
    auto script = VFX::CreateScript(VFX::AssetKind::Module, "Source script");
    auto emitter = VFX::CreateEmitterSource("Source emitter");
    const auto scriptId = script->id;
    const auto emitterId = emitter->id;
    VFX::SourceLibrary library;
    std::string error;
    ASSERT_TRUE(library.Add(*script, {}, error)) << error;
    ASSERT_TRUE(library.Add(*emitter, {}, error)) << error;
    const auto* storedScript = library.Script(scriptId);
    const auto* storedEmitter = library.EmitterAsset(emitterId);
    ASSERT_NE(storedScript, nullptr);
    ASSERT_NE(storedEmitter, nullptr);
    EXPECT_NE(storedScript, script.get());
    EXPECT_NE(storedEmitter, emitter.get());
    script->name = "Changed after add";
    emitter->name = "Changed after add";
    EXPECT_EQ(storedScript->name, "Source script");
    EXPECT_EQ(storedEmitter->name, "Source emitter");

    const auto snapshot = library;
    EXPECT_EQ(snapshot.Script(scriptId), storedScript);
    EXPECT_EQ(snapshot.EmitterAsset(emitterId), storedEmitter);
    EXPECT_FALSE(library.Add(*script, {}, error));
    EXPECT_EQ(snapshot.Script(scriptId)->name, "Source script");

    const auto duplicate = VFX::DuplicateScript(*storedScript);
    ASSERT_NE(duplicate, nullptr);
    EXPECT_NE(duplicate->id, storedScript->id);
    ASSERT_FALSE(duplicate->versions.empty());
    EXPECT_NE(duplicate->versions.front().id, storedScript->versions.front().id);
    EXPECT_EQ(duplicate->versions.front().graph.nodes.size(), storedScript->versions.front().graph.nodes.size());
}
}
