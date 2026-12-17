#include "IMGUI/Event.h"
#include "IMGUI/GUI.h"
#include "IMGUI/GUIStyle.h"
#include "IMGUI/GUIUtility.h"
#include "UI/Rendering/UIDrawSnapshot.h"
#include "UI/Rendering/UiDrawDataSnapshot.h"
#include "UI/Text/UIFontTextShaper.h"

#include <gtest/gtest.h>

namespace
{
using namespace NLS::IMGUI;

TEST(GlyphGeometryTests, LabelEmitsGlyphsAndTheLaterShaperDoesNotDuplicateThem)
{
    NLS::UI::SetUiFontAtlasTextureId(7u, 1u);
    Event event;
    event.type = EventType::Repaint;
    Event::SetCurrent(&event);
    GUIUtility::BeginGUI(EventType::Repaint);

    GUIStyle style;
    style.fontSize = 16;
    style.normal.textColor = { 1.0f, 1.0f, 1.0f, 1.0f };
    GUIContent content;
    content.text = "AB";
    NLS::UI::UIDrawSnapshot snapshot;
    GUI::Label({ 0.0f, 0.0f, 80.0f, 24.0f }, content, style, snapshot);

    ASSERT_EQ(snapshot.textRuns.size(), 1u);
    EXPECT_TRUE(snapshot.textRuns.front().geometryEmitted);
    EXPECT_FALSE(snapshot.vertices.empty());

    const auto vertexCount = snapshot.vertices.size();
    const auto batchCount = snapshot.batches.size();
    const auto appended = NLS::UI::AppendTextQuadGeometry(snapshot, 1u);
    EXPECT_EQ(appended, 0u);
    EXPECT_EQ(snapshot.vertices.size(), vertexCount);
    EXPECT_EQ(snapshot.batches.size(), batchCount);

    NLS::UI::ClearUiFontAtlasTextureId();
    Event::SetCurrent(nullptr);
}

TEST(GlyphGeometryTests, LaterPassEmitsOnlyPendingRunsAfterPreviouslyShapedText)
{
    NLS::UI::UIDrawSnapshot snapshot;
    NLS::UI::UIDrawTextRun run;
    run.text = "A";
    run.width = 64.0f;
    run.height = 20.0f;
    run.fontSize = 16.0f;
    run.fontPixelSize = 16u;
    snapshot.textRuns.push_back(run);
    ASSERT_EQ(NLS::UI::AppendTextQuadGeometry(snapshot, 1u), 1u);
    const auto vertexCount = snapshot.vertices.size();
    snapshot.textRuns.emplace_back();
    run.text = "B";
    run.batchAnchor = static_cast<uint32_t>(snapshot.batches.size());
    snapshot.textRuns.push_back(run);
    snapshot.textRuns.push_back(snapshot.textRuns.front());
    EXPECT_EQ(NLS::UI::AppendTextQuadGeometry(snapshot, 2u), 1u);
    EXPECT_TRUE(snapshot.textRuns[2].geometryEmitted);
    EXPECT_EQ(snapshot.vertices.size(), vertexCount * 2u);
    EXPECT_EQ(NLS::UI::AppendTextQuadGeometry(snapshot, 3u), 0u);
    EXPECT_EQ(snapshot.vertices.size(), vertexCount * 2u);
}

TEST(GlyphGeometryTests, FontGlyphBatchesUseTheStableAtlasSentinel)
{
    NLS::UI::SetUiFontAtlasTextureId(7u, 1u);
    NLS::UI::UIDrawSnapshot snapshot;
    NLS::UI::UIDrawTextRun run;
    run.text = "A";
    run.x = 0.0f;
    run.y = 0.0f;
    run.width = 8.0f;
    run.height = 16.0f;
    run.fontSize = 16.0f;
    run.fontPixelSize = 16u;
    run.batchAnchor = 0u;
    run.geometryEmitted = false;
    snapshot.textRuns.push_back(run);

    ASSERT_GT(NLS::UI::AppendTextQuadGeometry(snapshot, 1u), 0u);
    ASSERT_FALSE(snapshot.batches.empty());
    const auto& batch = snapshot.batches.back();
    EXPECT_EQ(batch.textureId, 0x4e55000000000000ull);
    const NLS::UI::UiTextureId batchTexture{ batch.textureId, batch.textureGeneration };
    EXPECT_TRUE(batchTexture.IsFontAtlas());

    NLS::UI::ClearUiFontAtlasTextureId();
}

TEST(GlyphGeometryTests, IsFontAtlasDoesNotMatchRegisteredImageTextureIds)
{
    const NLS::UI::UiTextureId empty;
    const NLS::UI::UiTextureId packedMarker{ 0x4e55000000000000ull, 1u };
    const NLS::UI::UiTextureId shortMarker{ 0x4e550001ull, 1u };
    const NLS::UI::UiTextureId imageOne{ 1u, 1u };
    const NLS::UI::UiTextureId imageSeven{ 7u, 1u };
    EXPECT_TRUE(empty.IsFontAtlas());
    EXPECT_TRUE(packedMarker.IsFontAtlas());
    EXPECT_TRUE(shortMarker.IsFontAtlas());
    EXPECT_FALSE(imageOne.IsFontAtlas());
    EXPECT_FALSE(imageSeven.IsFontAtlas());
}
}
