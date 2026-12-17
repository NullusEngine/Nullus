#include "UI/Controls/Foldout.h"
#include "UI/Core/UIEvent.h"
#include "UI/Rendering/UIDrawSnapshot.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <memory>

namespace
{
using namespace NLS::UI;

TEST(FoldoutTests, TogglingHidesAndRevealsContent)
{
    Foldout foldout("foldout");
    auto content = std::make_unique<UIElement>(UIElementType::Panel, "content");
    content->SetLayout(UILayoutParams{});
    auto* contentRaw = content.get();
    foldout.AddContent(std::move(content));
    foldout.LayoutWith({ 200.0f, 200.0f });

    EXPECT_TRUE(foldout.IsExpanded());
    EXPECT_TRUE(contentRaw->GetParent()->GetStyle().visible);

    UIEvent click;
    click.type = UIEventType::Click;
    foldout.PerformDefaultAction(click);
    EXPECT_FALSE(foldout.IsExpanded());
    EXPECT_FALSE(contentRaw->GetParent()->GetStyle().visible);
    EXPECT_TRUE(click.consumed);

    UIEvent second;
    second.type = UIEventType::Click;
    foldout.PerformDefaultAction(second);
    EXPECT_TRUE(foldout.IsExpanded());
    EXPECT_TRUE(contentRaw->GetParent()->GetStyle().visible);
}

TEST(FoldoutTests, TheArrowIsAnEightByNineGlyphInA13PixelBox)
{
    // The foldout arrow glyph is 9px across by 8px along its pointing axis inside a 13px
    // box at the header's left edge, centred on the line; collapsed it transposes. The 6px
    // triangle this replaced was roughly half that size and sat inside the label's margin
    // without filling it.
    Foldout foldout("foldout");
    foldout.SetText("Section");
    foldout.LayoutWith({ 200.0f, 200.0f });

    const auto arrowBounds = [&foldout]()
    {
        UIDrawSnapshot snapshot;
        foldout.BuildDrawSnapshot(snapshot);
        for (const auto& batch : snapshot.batches)
        {
            if (batch.vertexCount != 3u)
                continue;
            float minX = snapshot.vertices[batch.firstVertex].position[0];
            float maxX = minX;
            float minY = snapshot.vertices[batch.firstVertex].position[1];
            float maxY = minY;
            for (uint32_t index = 1u; index < batch.vertexCount; ++index)
            {
                const auto& vertex = snapshot.vertices[batch.firstVertex + index];
                minX = (std::min)(minX, vertex.position[0]);
                maxX = (std::max)(maxX, vertex.position[0]);
                minY = (std::min)(minY, vertex.position[1]);
                maxY = (std::max)(maxY, vertex.position[1]);
            }
            return std::array<float, 4>{minX, minY, maxX, maxY};
        }
        return std::array<float, 4>{};
    };

    const auto expanded = arrowBounds();
    EXPECT_NEAR(expanded[2] - expanded[0], 9.0f, 0.1f);
    EXPECT_NEAR(expanded[3] - expanded[1], 8.0f, 0.1f);
    EXPECT_NEAR((expanded[0] + expanded[2]) * 0.5f, 8.5f, 0.1f);
    EXPECT_NEAR((expanded[1] + expanded[3]) * 0.5f, 10.0f, 0.1f);

    foldout.SetExpandedWithoutNotify(false);
    const auto collapsed = arrowBounds();
    EXPECT_NEAR(collapsed[2] - collapsed[0], 8.0f, 0.1f);
    EXPECT_NEAR(collapsed[3] - collapsed[1], 9.0f, 0.1f);
    EXPECT_NEAR((collapsed[1] + collapsed[3]) * 0.5f, 10.0f, 0.1f);
}
}
