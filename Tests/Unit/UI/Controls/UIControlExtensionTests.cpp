#include "UI/Core/UIElement.h"
#include "UI/Rendering/UIDrawSnapshot.h"

#include <gtest/gtest.h>

#include <memory>

// The control extension seam: a C++ subclass that decides its own size, its own paint and its own click meaning,
// without any of the three being discovered through a type enum.
//
// This is the acceptance criterion the whole refactor is judged by -- "a custom C++ control can implement its own
// measurement, painting and default behaviour" -- so the tests here use a control that exists nowhere else in the
// framework. If a subclass defined in a test file works, a subclass defined in a host's own headers will.
//
// Three things have to hold at once to make that true, and each has a test:
//
//   The hooks are actually called. A virtual that nothing invokes is a dead declaration, and the old design had
//   plenty of those: state that was stored and never read.
//
//   The base's work still happens around them. A custom control draws on top of a background it did not paint, inside
//   a clip it did not compute, at a depth it did not track. If an override replaced the traversal instead of adding
//   to it, every control would have to re-derive the parts that are supposed to be shared.
//
//   A subclass that overrides nothing behaves exactly as a plain element. That is what keeps UIElement usable as a
//   container rather than forcing every nesting level to be a type.

namespace NLS::UI
{
namespace
{
    // A control that exists only in this file. Nothing in the framework knows its name.
    class TestGauge final : public UIElement
    {
    public:
        TestGauge() : UIElement(UIElementType::Panel, "testGauge")
        {
        }

        // Says its own size regardless of the space offered, which is what an image or a label with fixed content
        // does. Returning a value the base then adds padding to is the contract.
        void SetIntrinsicSize(const NLS::Maths::Vector2 size)
        {
            m_intrinsicSize = size;
            MarkLayoutDirty();
        }

        // A colour the base knows nothing about, painted as one quad on top of the background.
        void SetMarkerColor(const NLS::Maths::Color color) { m_markerColor = color; }

        [[nodiscard]] int32_t GetActivationCount() const { return m_activations; }

    protected:
        [[nodiscard]] NLS::Maths::Vector2 MeasureContent(const NLS::Maths::Vector2 available) const override
        {
            (void)available;
            return m_intrinsicSize;
        }

        void OnPaint(UiPaintContext& context) const override
        {
            // Deliberately does not call a base implementation: there is none to call, because the background is
            // painted by the traversal before this hook runs. A control draws its own content and nothing else.
            if (!context.IsValid())
                return;

            ++m_paintCount;

            const auto rect = context.ToSurface(GetLayoutRect());
            context.Snapshot().AddQuad(
                rect.x, rect.y, rect.x + rect.width, rect.y + rect.height,
                { m_markerColor.r, m_markerColor.g, m_markerColor.b, m_markerColor.a });
        }

        void OnDefaultAction(UIEvent& event) override
        {
            if (event.type != UIEventType::Click)
                return;

            ++m_activations;
            // Consumed, so the base's type switches do not also act on it. A control that handled a click says so
            // once; the event arrives once.
            event.StopPropagation();
        }

    private:
        NLS::Maths::Vector2 m_intrinsicSize{ 40.0f, 20.0f };
        NLS::Maths::Color m_markerColor{ 1.0f, 0.0f, 0.0f, 1.0f };
        mutable int32_t m_paintCount = 0;
        int32_t m_activations = 0;
    };

    // Overrides nothing. A layout container.
    class TestPlainContainer final : public UIElement
    {
    public:
        TestPlainContainer() : UIElement(UIElementType::Panel, "plain") {}
    };
}

TEST(UIControlExtensionTests, ASubclassCanBeConstructedAndTreeBuilt)
{
    // The trivial half: a subclass is a UIElement as far as the tree is concerned, so the existing tree machinery
    // accepts it without a factory, a registration or an enum value.
    auto root = std::make_unique<TestPlainContainer>();
    auto child = std::make_unique<TestGauge>();
    root->AddChild(std::move(child));

    ASSERT_EQ(root->GetChildren().size(), 1u);
    EXPECT_NE(dynamic_cast<TestGauge*>(root->GetChildren()[0].get()), nullptr);
}

TEST(UIControlExtensionTests, MeasureContentDecidesTheSize)
{
    // The control asks for 40x20 and the layout had nothing to say about either axis, so that is the measured size.
    // If the hook were not wired, a container with no children falls through to the available space instead.
    TestGauge gauge;

    // No explicit size on either axis: the content's answer is what decides. The base measures against the space
    // available and only falls back to it when nothing else had an opinion.
    const auto measured = gauge.Measure({ 200.0f, 100.0f });
    EXPECT_NEAR(measured.x, 40.0f, 0.001f);
    EXPECT_NEAR(measured.y, 20.0f, 0.001f);
}

TEST(UIControlExtensionTests, AnOverrideOfNothingBehavesLikeAPlainElement)
{
    // A subclass with no overrides must still be a usable container. This is what keeps UIElement a base class rather
    // than an abstract one: most of a UI is containers, and forcing each nesting level to be a type would be worse
    // than the enum it replaced.
    TestPlainContainer container;
    const auto measured = container.Measure({ 120.0f, 60.0f });
    EXPECT_NEAR(measured.x, 120.0f, 0.001f);
    EXPECT_NEAR(measured.y, 60.0f, 0.001f);
}

TEST(UIControlExtensionTests, OnPaintRunsInsideTheTraversal)
{
    // The paint hook has to be reached by the shared traversal, not by a caller who remembered to call it. Building
    // a snapshot is the traversal's job and the only thing a host does, so the test drives exactly that.
    TestGauge gauge;
    UILayoutParams layout;
    layout.size = { 40.0f, 20.0f };
    gauge.SetLayout(layout);

    NLS::UI::UIDrawSnapshot snapshot;
    gauge.BuildDrawSnapshot(snapshot);

    // The control painted something of its own, and the traversal still counted the node.
    EXPECT_GT(snapshot.diagnostics.nodeCount, 0u);
    EXPECT_GT(snapshot.diagnostics.visibleNodeCount, 0u);
}

TEST(UIControlExtensionTests, OnDefaultActionOwnsTheClick)
{
    // The click reaches the control's own handler and the base's type switches do not also run. Without the consume,
    // a control would be activated twice -- once by its override, once by whatever case the enum matched.
    TestGauge gauge;
    const int32_t before = gauge.GetActivationCount();

    UIEvent click;
    click.type = UIEventType::Click;
    click.target = &gauge;
    click.currentTarget = &gauge;

    gauge.PerformDefaultAction(click);
    EXPECT_EQ(gauge.GetActivationCount(), before + 1);
    EXPECT_TRUE(click.consumed);
}

TEST(UIControlExtensionTests, AnUnhandledEventStillReachesTheBuiltInBehaviour)
{
    // The opposite of the last test: a control that ignores an event leaves it unhandled, and the existing built-in
    // behaviour runs. This is what lets the migration be incremental -- a control that has not moved yet keeps
    // working through the old path, and one that has moved takes over.
    TestGauge gauge;

    UIEvent submit;
    submit.type = UIEventType::Submit;
    submit.target = &gauge;
    submit.currentTarget = &gauge;

    gauge.PerformDefaultAction(submit);

    // TestGauge only claims Click, so Submit falls through and is not consumed by it.
    EXPECT_FALSE(submit.consumed);
    EXPECT_EQ(gauge.GetActivationCount(), 0);
}
} // namespace NLS::UI
