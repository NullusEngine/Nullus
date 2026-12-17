#include <gtest/gtest.h>

#include "Animation/AnimationDocument.h"


// These types live in NLS::Editor; this file is in NLS::Tests and names them unqualified.
using namespace NLS::Editor;
namespace
{
namespace Animation = NLS::Animation;
namespace Editor = NLS::Editor;

TEST(AnimationDocumentIdentity, EditUndoAndRedoPreserveTheWorkingObjectAndGraphData)
{
    Editor::EditorUndoService undo;
    Editor::AnimationDocument document(&undo);
    const auto* working = document.Get<Animation::GraphAsset>();
    ASSERT_NE(working, nullptr);
    ASSERT_EQ(working->nodes.size(), 2u);
    const auto originalOutput = working->output;

    Editor::Asset snapshot;
    ASSERT_TRUE(document.Clone(snapshot)) << document.Error();
    auto* edit = Editor::GetAnimationAsset<Animation::GraphAsset>(snapshot);
    ASSERT_NE(edit, nullptr);
    EXPECT_NE(edit, working);
    edit->output = edit->nodes.front().id;
    edit->nodes.front().position = {12.0f, 24.0f};
    EXPECT_EQ(working->output, originalOutput);

    ASSERT_TRUE(document.Edit(std::move(snapshot), "Change graph")) << document.Error();
    EXPECT_EQ(document.Get<Animation::GraphAsset>(), working);
    EXPECT_EQ(working->output, working->nodes.front().id);
    EXPECT_FLOAT_EQ(working->nodes.front().position[0], 12.0f);

    ASSERT_TRUE(undo.RequestUndo().Succeeded());
    EXPECT_EQ(document.Get<Animation::GraphAsset>(), working);
    EXPECT_EQ(working->output, originalOutput);
    EXPECT_FLOAT_EQ(working->nodes.front().position[0], 0.0f);

    ASSERT_TRUE(undo.RequestRedo().Succeeded());
    EXPECT_EQ(document.Get<Animation::GraphAsset>(), working);
    EXPECT_EQ(working->output, working->nodes.front().id);
    EXPECT_FLOAT_EQ(working->nodes.front().position[0], 12.0f);
}

TEST(AnimationDocumentIdentity, InvalidRestoreAndWrongAssetTypeLeaveTheDocumentUntouched)
{
    Editor::AnimationDocument document;
    const auto* working = document.Get<Animation::GraphAsset>();
    ASSERT_NE(working, nullptr);
    const auto source = document.State().source;
    const auto output = working->output;

    EXPECT_FALSE(document.Restore("{"));
    EXPECT_EQ(document.State().source, source);
    EXPECT_EQ(document.Get<Animation::GraphAsset>(), working);
    EXPECT_EQ(working->output, output);

    Editor::Asset incompatible = std::make_unique<Animation::ClipAsset>();
    EXPECT_FALSE(document.Edit(std::move(incompatible), "Wrong type"));
    EXPECT_EQ(document.State().source, source);
    EXPECT_EQ(document.Get<Animation::GraphAsset>(), working);
}

TEST(AnimationDocumentIdentity, ClonePreservesTypedSpecialDataWithoutSharingIt)
{
    Editor::AnimationDocument document;
    auto clip = std::make_unique<Animation::ClipAsset>();
    clip->id = "clip";
    clip->notifies.push_back({1, "Step", "payload", .25, .25, .01f});
    document.New(std::move(clip), "Clip.animclip");
    const auto* workingClip = document.Get<Animation::ClipAsset>();
    Editor::Asset clipSnapshot;
    ASSERT_TRUE(document.Clone(clipSnapshot)) << document.Error();
    auto* clonedClip = Editor::GetAnimationAsset<Animation::ClipAsset>(clipSnapshot);
    ASSERT_NE(clonedClip, nullptr);
    ASSERT_EQ(clonedClip->notifies.size(), 1u);
    clonedClip->notifies.front().name = "Changed";
    EXPECT_EQ(workingClip->notifies.front().name, "Step");

    auto mask = std::make_unique<Animation::BoneMaskAsset>();
    mask->id = "mask";
    mask->weights["root"] = .75f;
    document.New(std::move(mask), "Mask.bonemask");
    const auto* workingMask = document.Get<Animation::BoneMaskAsset>();
    Editor::Asset maskSnapshot;
    ASSERT_TRUE(document.Clone(maskSnapshot)) << document.Error();
    auto* clonedMask = Editor::GetAnimationAsset<Animation::BoneMaskAsset>(maskSnapshot);
    ASSERT_NE(clonedMask, nullptr);
    EXPECT_FLOAT_EQ(clonedMask->weights.at("root"), .75f);
    clonedMask->weights["root"] = .25f;
    EXPECT_FLOAT_EQ(workingMask->weights.at("root"), .75f);
}
}
