#include "UI/Core/UIElement.h"
#include "UI/Overlay/OverlayCanvas.h"

#include <gtest/gtest.h>

namespace
{
using namespace NLS::UI;

TEST(OverlayCanvasTests, OrdersLayersAndTestsVisibility)
{
    UIOverlayCanvas canvas;
    auto lowContent = std::make_unique<UIElement>(UIElementType::Panel, "low");
    lowContent->SetInteractive(true);
    auto* lowRaw = lowContent.get();
    auto highContent = std::make_unique<UIElement>(UIElementType::Panel, "high");
    highContent->SetInteractive(true);
    auto* highRaw = highContent.get();

    const auto low = canvas.AddLayer(*lowRaw, { 0.0f, 0.0f, 100.0f, 100.0f }, 1u);
    const auto high = canvas.AddLayer(*highRaw, { 0.0f, 0.0f, 100.0f, 100.0f }, 2u);
    EXPECT_EQ(canvas.GetTopmostIndex(), high);
    EXPECT_EQ(canvas.HitTest({ 50.0f, 50.0f }), highRaw);

    canvas.SetLayerVisible(high, false);
    EXPECT_EQ(canvas.HitTest({ 50.0f, 50.0f }), lowRaw);
    EXPECT_TRUE(canvas.RemoveLayer(low));
    EXPECT_EQ(canvas.GetLayerCount(), 1u);
    canvas.Clear();
    EXPECT_EQ(canvas.GetLayerCount(), 0u);
}

TEST(OverlayCanvasTests, ModalLayerBlocksLowerLayers)
{
    UIOverlayCanvas canvas;
    auto lowContent = std::make_unique<UIElement>(UIElementType::Panel, "low");
    lowContent->SetInteractive(true);
    auto highContent = std::make_unique<UIElement>(UIElementType::Panel, "modal");
    highContent->SetInteractive(true);
    auto* lowRaw = lowContent.get();
    auto* highRaw = highContent.get();
    canvas.AddLayer(*lowRaw, { 0.0f, 0.0f, 100.0f, 100.0f }, 1u);
    canvas.AddLayer(*highRaw, { 0.0f, 0.0f, 100.0f, 100.0f }, 2u, true);

    EXPECT_EQ(canvas.HitTest({ 50.0f, 50.0f }), highRaw);
    EXPECT_EQ(canvas.HitTest({ 150.0f, 150.0f }), nullptr);
}
}
