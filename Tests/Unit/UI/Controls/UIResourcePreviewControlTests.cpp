#include "UI/Controls/ResourcePreviewControl.h"

#include <gtest/gtest.h>

#include <memory>

// A preview that is produced later than it is asked for.
//
// The old ResourcePreviewControl was an ImGui drawing call that also owned the request/result protocol. What is here
// is that protocol, which is where the failures worth testing live: showing another row's thumbnail, keeping a
// result whose resource no longer exists, and repainting every frame while a thumbnail sits still.

namespace NLS::UI
{
namespace
{
    PreviewRequest MakeRequest(const std::string& identity, const uint64_t revision = 1u)
    {
        PreviewRequest request;
        request.identity = identity;
        request.revision = revision;
        request.size = 128u;
        return request;
    }

    PreviewImage MakeImage(const std::string& identity, const uint64_t revision = 1u)
    {
        PreviewImage image;
        image.identity = identity;
        image.revision = revision;
        image.hasImage = true;
        image.texture.value = 7u;
        image.texture.generation = 1u;
        image.dimensions = { 128.0f, 128.0f };
        return image;
    }
}

TEST(ResourcePreviewTests, AResultForTheRequestIsAccepted)
{
    ResourcePreviewState state;
    const auto request = MakeRequest("asset/a");
    ASSERT_TRUE(AcceptPreviewResult(state, request, MakeImage("asset/a")));
    ASSERT_TRUE(state.image.has_value());
    EXPECT_EQ(state.image->texture.value, 7u);
}

TEST(ResourcePreviewTests, AResultForAnotherIdentityIsRefused)
{
    // The list scrolled, the property changed. Storing it would show the previous row's thumbnail under the current
    // row's name, which is the failure this check exists for.
    ResourcePreviewState state;
    const auto request = MakeRequest("asset/a");
    EXPECT_FALSE(AcceptPreviewResult(state, request, MakeImage("asset/b")));
    EXPECT_FALSE(state.image.has_value());
}

TEST(ResourcePreviewTests, AResultForALifetimeThatEndedIsRefused)
{
    // The thing being previewed no longer exists. Storing the result would keep a texture alive that is about to be
    // released, and the control would draw a stale id.
    ResourcePreviewState state;

    PreviewRequest request;
    request.identity = "asset/a";
    request.revision = 1u;

    auto token = std::make_shared<int>(0);
    request.lifetime = token;
    // The only owner is dropped, which is what a closed document looks like from the provider's side.
    token.reset();

    EXPECT_FALSE(AcceptPreviewResult(state, request, MakeImage("asset/a")));
    EXPECT_FALSE(state.image.has_value());
}

TEST(ResourcePreviewTests, AProviderWithNoAnswerKeepsTheStoredImage)
{
    // A thumbnail is produced off the render thread, so the first frames of a scroll have no answer yet. Flashing
    // blank between them is the artifact this keeps from happening.
    ResourcePreviewState state;
    ResourcePreviewControl control;
    control.SetState(state);

    const auto request = MakeRequest("asset/a");
    ASSERT_TRUE(control.Resolve(request, [](const PreviewRequest&) { return MakeImage("asset/a"); }).changed);
    ASSERT_TRUE(control.HasImage());

    const auto again = control.Resolve(request, [](const PreviewRequest&) { return std::nullopt; });
    EXPECT_FALSE(again.changed);
    EXPECT_TRUE(control.HasImage());
}

TEST(ResourcePreviewTests, ASecondIdenticalAnswerReportsNoChange)
{
    // A control that reported a change for every call would make its host repaint every frame while a thumbnail sat
    // still.
    ResourcePreviewState state;
    ResourcePreviewControl control;
    control.SetState(state);

    const auto request = MakeRequest("asset/a");
    EXPECT_TRUE(control.Resolve(request, [](const PreviewRequest&) { return MakeImage("asset/a"); }).changed);

    // The same image again: nothing the host needs to know about.
    EXPECT_FALSE(control.Resolve(request, [](const PreviewRequest&) { return MakeImage("asset/a"); }).changed);
}

TEST(ResourcePreviewTests, ANewRevisionReportsAChange)
{
    // The resource was edited, so what is shown is stale even though the image has not arrived yet. Without this a
    // caller that bumped the revision would not repaint and would keep showing the old thumbnail.
    ResourcePreviewState state;
    ResourcePreviewControl control;
    control.SetState(state);

    ASSERT_TRUE(control.Resolve(MakeRequest("asset/a", 1u), [](const PreviewRequest&) {
        return MakeImage("asset/a", 1u);
    }).changed);

    EXPECT_TRUE(control.Resolve(MakeRequest("asset/a", 2u), [](const PreviewRequest&) { return std::nullopt; }).changed);
}

TEST(ResourcePreviewTests, AMessageShowsOnlyWhenThereIsNoImage)
{
    // The message is what is drawn in place of an image: a missing asset, an unsupported type. A provider that
    // returned both would be describing why a preview that is showing could not be produced.
    ResourcePreviewState state;
    ResourcePreviewControl control;
    control.SetState(state);

    PreviewImage failed;
    failed.identity = "asset/a";
    failed.revision = 1u;
    failed.hasImage = false;
    failed.message = "No preview for this type";

    control.Resolve(MakeRequest("asset/a"), [failed](const PreviewRequest&) { return failed; });

    EXPECT_FALSE(control.HasImage());
    EXPECT_EQ(control.GetMessage(), std::string("No preview for this type"));

    // With an image, the message is not drawn, so it is not reported.
    control.Resolve(MakeRequest("asset/b"), [](const PreviewRequest&) { return MakeImage("asset/b"); });
    EXPECT_TRUE(control.HasImage());
    EXPECT_TRUE(control.GetMessage().empty());
}

TEST(ResourcePreviewTests, InvalidateDropsTheStoredPreviewAndItsIdentity)
{
    // The identity goes with the image, so a re-request for the same resource does not compare equal to what was
    // dropped and report no change while showing nothing.
    ResourcePreviewState state;
    ResourcePreviewControl control;
    control.SetState(state);

    ASSERT_TRUE(control.Resolve(MakeRequest("asset/a"), [](const PreviewRequest&) {
        return MakeImage("asset/a");
    }).changed);
    ASSERT_TRUE(control.HasImage());

    control.Invalidate();
    EXPECT_FALSE(control.HasImage());
    EXPECT_TRUE(control.GetMessage().empty());

    // A re-request after invalidation is a change, because there is nothing stored to compare against.
    EXPECT_TRUE(control.Resolve(MakeRequest("asset/a"), [](const PreviewRequest&) {
        return MakeImage("asset/a");
    }).changed);
}

TEST(ResourcePreviewTests, AControlWithNoStateReportsNothing)
{
    // A caller constructs its control and hands it the state later. A frame drawn in between must not dereference
    // nothing.
    ResourcePreviewControl control;
    EXPECT_FALSE(control.HasImage());
    EXPECT_TRUE(control.GetMessage().empty());
    EXPECT_FALSE(control.Resolve(MakeRequest("asset/a"), nullptr).changed);
}

TEST(ResourcePreviewTests, ARefusedAnswerIsNotAChange)
{
    // The result belonged to something else or to a lifetime that ended. The caller has already moved on, so there
    // is nothing to repaint and nothing to report.
    ResourcePreviewState state;
    ResourcePreviewControl control;
    control.SetState(state);

    const auto request = MakeRequest("asset/a");
    EXPECT_FALSE(control.Resolve(request, [](const PreviewRequest&) { return MakeImage("asset/other"); }).changed);
    EXPECT_FALSE(control.HasImage());
}
} // namespace NLS::UI
