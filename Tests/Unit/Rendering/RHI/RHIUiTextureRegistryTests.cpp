#include <gtest/gtest.h>

#include <cstdint>
#include <memory>
#include <optional>
#include <type_traits>
#include <utility>
#include <vector>

#include "Rendering/RHI/Core/RHIResource.h"
#include "Rendering/UI/RHIUiTextureRegistry.h"

namespace
{
    constexpr auto kPreviousFrameOrStatic =
        NLS::UI::UiTextureSynchronizationScope::PreviousFrameOrStatic;

    class TestTexture final : public NLS::Render::RHITexture
    {
    public:
        explicit TestTexture(
            const NLS::Render::ResourceState state = NLS::Render::ResourceState::ShaderRead)
            : m_state(state)
        {
        }

        std::string_view GetDebugName() const override { return "RHIUiTextureRegistryTestsTexture"; }
        const NLS::Render::RHITextureDesc& GetDesc() const override { return m_desc; }
        NLS::Render::ResourceState GetState() const override
        {
            return m_state;
        }

        void SetState(const NLS::Render::ResourceState state)
        {
            m_state = state;
        }

    private:
        NLS::Render::RHITextureDesc m_desc {};
        NLS::Render::ResourceState m_state = NLS::Render::ResourceState::ShaderRead;
    };

    class TestTextureView final : public NLS::Render::RHITextureView
    {
    public:
        explicit TestTextureView(std::shared_ptr<NLS::Render::RHITexture> texture)
            : m_texture(std::move(texture))
        {
        }

        std::string_view GetDebugName() const override { return "RHIUiTextureRegistryTestsTextureView"; }
        const NLS::Render::RHITextureViewDesc& GetDesc() const override { return m_desc; }
        const std::shared_ptr<NLS::Render::RHITexture>& GetTexture() const override { return m_texture; }

    private:
        NLS::Render::RHITextureViewDesc m_desc {};
        std::shared_ptr<NLS::Render::RHITexture> m_texture;
    };

    NLS::UI::UiDrawDataSnapshot MakeTextureSnapshot(
        const uint64_t frameId,
        const NLS::UI::UiTextureId textureId)
    {
        NLS::UI::UiDrawDataSnapshot snapshot;
        snapshot.frameId = frameId;
        NLS::UI::UiDrawListSnapshot drawList;
        NLS::UI::UiDrawCommandSnapshot command;
        command.textureId = textureId;
        drawList.commands.push_back(command);
        snapshot.drawLists.push_back(std::move(drawList));
        return snapshot;
    }
}

TEST(RHIUiTextureRegistryTests, TextureRegistryContractHeaderExists)
{
    NLS::Render::RHIUiTextureRegistry registry;
    const auto entry = registry.Resolve({ 1u, 1u });

    EXPECT_FALSE(entry.has_value());
}

TEST(RHIUiTextureRegistryTests, ResolveReturnsCopiedEntryInsteadOfRawMapPointer)
{
    using ResolveResult = decltype(std::declval<const NLS::Render::RHIUiTextureRegistry&>().Resolve(
        NLS::UI::UiTextureId {}));

    EXPECT_TRUE((std::is_same_v<
        ResolveResult,
        std::optional<NLS::Render::RHIUiTextureRegistryEntry>>));
}

TEST(RHIUiTextureRegistryTests, RejectsNullTextureViewsWithoutConsumingStableIds)
{
    NLS::Render::RHIUiTextureRegistry registry;

    const auto nullId = registry.RegisterTextureView(
        nullptr,
        kPreviousFrameOrStatic);

    EXPECT_FALSE(nullId.IsValid());

    auto texture = std::make_shared<TestTexture>();
    auto textureView = std::make_shared<TestTextureView>(texture);
    const auto firstValidId = registry.RegisterTextureView(
        textureView,
        kPreviousFrameOrStatic);

    EXPECT_TRUE(firstValidId.IsValid());
    EXPECT_EQ(firstValidId.value, 1u);
    EXPECT_EQ(firstValidId.generation, 1u);
}

TEST(RHIUiTextureRegistryTests, RejectsSameFrameProducerScopeWithoutProducerDependency)
{
    NLS::Render::RHIUiTextureRegistry registry;
    auto texture = std::make_shared<TestTexture>();
    auto textureView = std::make_shared<TestTextureView>(texture);

    const auto sameFrameId = registry.RegisterTextureView(
        textureView,
        NLS::UI::UiTextureSynchronizationScope::SameFrameProducer);

    EXPECT_FALSE(sameFrameId.IsValid());
    EXPECT_FALSE(registry.Resolve(sameFrameId).has_value());
}

TEST(RHIUiTextureRegistryTests, RejectsPreviousFrameStaticTextureViewsThatAreNotShaderReadable)
{
    NLS::Render::RHIUiTextureRegistry registry;
    auto renderTargetTexture = std::make_shared<TestTexture>(NLS::Render::ResourceState::RenderTarget);
    auto renderTargetView = std::make_shared<TestTextureView>(renderTargetTexture);

    const auto id = registry.RegisterTextureView(
        renderTargetView,
        kPreviousFrameOrStatic);

    EXPECT_FALSE(id.IsValid())
        << "PreviousFrameOrStatic UI textures must already be in ShaderRead state; same-frame producers need "
           "explicit dependency metadata instead of an implicit Unknown->ShaderRead transition.";
    EXPECT_FALSE(registry.Resolve(id).has_value());
}

TEST(RHIUiTextureRegistryTests, ReRegisteringSameTextureViewReturnsStableIdentity)
{
    NLS::Render::RHIUiTextureRegistry registry;
    auto texture = std::make_shared<TestTexture>();
    auto textureView = std::make_shared<TestTextureView>(texture);

    const auto firstId = registry.RegisterTextureView(
        textureView,
        kPreviousFrameOrStatic);
    const auto secondId = registry.RegisterTextureView(
        textureView,
        kPreviousFrameOrStatic);

    EXPECT_EQ(secondId.value, firstId.value);
    EXPECT_EQ(secondId.generation, firstId.generation);

    const auto entry = registry.Resolve(firstId);
    ASSERT_TRUE(entry.has_value());
    EXPECT_EQ(entry->textureView, textureView);
}

TEST(RHIUiTextureRegistryTests, ReRegisteringLiveTextureViewIgnoresTransientRenderTargetState)
{
    NLS::Render::RHIUiTextureRegistry registry;
    auto texture = std::make_shared<TestTexture>();
    auto textureView = std::make_shared<TestTextureView>(texture);

    const auto firstId = registry.RegisterTextureView(
        textureView,
        kPreviousFrameOrStatic);
    ASSERT_TRUE(firstId.IsValid());

    texture->SetState(NLS::Render::ResourceState::RenderTarget);
    const auto secondId = registry.RegisterTextureView(
        textureView,
        kPreviousFrameOrStatic);

    EXPECT_EQ(secondId.value, firstId.value);
    EXPECT_EQ(secondId.generation, firstId.generation);
    EXPECT_TRUE(registry.ContainsLiveTextureView(textureView));
}

TEST(RHIUiTextureRegistryTests, ReleasedTextureViewNoLongerResolvesForNewSnapshots)
{
    NLS::Render::RHIUiTextureRegistry registry;
    auto texture = std::make_shared<TestTexture>();
    auto textureView = std::make_shared<TestTextureView>(texture);

    const auto id = registry.RegisterTextureView(textureView, kPreviousFrameOrStatic);
    ASSERT_TRUE(registry.Resolve(id).has_value());

    registry.ReleaseTextureView(textureView, 7u);

    EXPECT_FALSE(registry.Resolve(id).has_value());
}

TEST(RHIUiTextureRegistryTests, ReleasedTextureViewStillResolvesForPublishedFrameUntilRetired)
{
    NLS::Render::RHIUiTextureRegistry registry;
    auto texture = std::make_shared<TestTexture>();
    auto textureView = std::make_shared<TestTextureView>(texture);

    const auto id = registry.RegisterTextureView(textureView, kPreviousFrameOrStatic);
    ASSERT_TRUE(id.IsValid());

    registry.ReleaseTextureView(textureView, 7u);

    const auto inFlightEntry = registry.ResolveForFrame(id, 7u);
    ASSERT_TRUE(inFlightEntry.has_value());
    EXPECT_EQ(inFlightEntry->textureView, textureView);

    EXPECT_FALSE(registry.ResolveForFrame(id, 8u).has_value());
    registry.ReleaseRetiredTextureViewsUpTo(7u);
    EXPECT_FALSE(registry.ResolveForFrame(id, 7u).has_value());
}

TEST(RHIUiTextureRegistryTests, ReferencedIdentityMatchesFrameResolvableRetiredTexture)
{
    NLS::Render::RHIUiTextureRegistry registry;
    auto texture = std::make_shared<TestTexture>();
    auto textureView = std::make_shared<TestTextureView>(texture);
    const auto id = registry.RegisterTextureView(textureView, kPreviousFrameOrStatic);
    ASSERT_TRUE(id.IsValid());

    const uint64_t textureIdentity = static_cast<uint64_t>(
        reinterpret_cast<std::uintptr_t>(texture.get()));
    registry.ReleaseTextureView(textureView, 7u);

    const auto inFlightIdentities = registry.CollectReferencedTextureIdentities(
        MakeTextureSnapshot(7u, id));
    ASSERT_EQ(inFlightIdentities.size(), 1u);
    EXPECT_EQ(inFlightIdentities.front(), textureIdentity);
    EXPECT_TRUE(registry.ContainsSampledTextureIdentity(textureIdentity, 7u));

    EXPECT_TRUE(registry.CollectReferencedTextureIdentities(
        MakeTextureSnapshot(8u, id)).empty());
    EXPECT_FALSE(registry.ContainsSampledTextureIdentity(textureIdentity, 8u));
}

TEST(RHIUiTextureRegistryTests, ReleaseRetainsTextureViewEntryUntilRetiredFrame)
{
#if defined(NLS_ENABLE_TEST_HOOKS)
    NLS::Render::RHIUiTextureRegistry registry;
    auto texture = std::make_shared<TestTexture>();
    auto textureView = std::make_shared<TestTextureView>(texture);

    const auto id = registry.RegisterTextureView(textureView, kPreviousFrameOrStatic);
    ASSERT_TRUE(id.IsValid());
    ASSERT_EQ(registry.GetEntryCountForTesting(), 1u);

    registry.ReleaseTextureView(textureView, 8u);

    EXPECT_EQ(registry.GetEntryCountForTesting(), 1u);
    registry.ReleaseRetiredTextureViewsUpTo(7u);
    EXPECT_EQ(registry.GetEntryCountForTesting(), 1u);
    registry.ReleaseRetiredTextureViewsUpTo(8u);
    EXPECT_EQ(registry.GetEntryCountForTesting(), 0u);
#else
    GTEST_SKIP() << "Requires NLS_ENABLE_TEST_HOOKS.";
#endif
}

TEST(RHIUiTextureRegistryTests, ReleaseRetirementQueueDrainsOnlyCompletedFrames)
{
#if defined(NLS_ENABLE_TEST_HOOKS)
    NLS::Render::RHIUiTextureRegistry registry;
    auto firstTexture = std::make_shared<TestTexture>();
    auto firstView = std::make_shared<TestTextureView>(firstTexture);
    auto secondTexture = std::make_shared<TestTexture>();
    auto secondView = std::make_shared<TestTextureView>(secondTexture);

    const auto firstId = registry.RegisterTextureView(firstView, kPreviousFrameOrStatic);
    const auto secondId = registry.RegisterTextureView(secondView, kPreviousFrameOrStatic);
    ASSERT_TRUE(firstId.IsValid());
    ASSERT_TRUE(secondId.IsValid());

    registry.ReleaseTextureView(firstView, 5u);
    registry.ReleaseTextureView(secondView, 7u);

    EXPECT_EQ(registry.GetEntryCountForTesting(), 2u);
    EXPECT_EQ(registry.GetPendingRetiredEntryCountForTesting(), 2u);

    registry.ReleaseRetiredTextureViewsUpTo(5u);
    EXPECT_EQ(registry.GetEntryCountForTesting(), 1u);
    EXPECT_EQ(registry.GetPendingRetiredEntryCountForTesting(), 1u);
    EXPECT_FALSE(registry.ResolveForFrame(firstId, 5u).has_value());
    EXPECT_TRUE(registry.ResolveForFrame(secondId, 7u).has_value());

    registry.ReleaseRetiredTextureViewsUpTo(7u);
    EXPECT_EQ(registry.GetEntryCountForTesting(), 0u);
    EXPECT_EQ(registry.GetPendingRetiredEntryCountForTesting(), 0u);
#else
    GTEST_SKIP() << "Requires NLS_ENABLE_TEST_HOOKS.";
#endif
}

TEST(RHIUiTextureRegistryTests, ReRegisteringReleasedTextureViewUsesNewIdentityWhileOldEntryIsRetained)
{
#if defined(NLS_ENABLE_TEST_HOOKS)
    NLS::Render::RHIUiTextureRegistry registry;
    auto texture = std::make_shared<TestTexture>();
    auto textureView = std::make_shared<TestTextureView>(texture);

    const auto firstId = registry.RegisterTextureView(textureView, kPreviousFrameOrStatic);
    ASSERT_TRUE(firstId.IsValid());

    registry.ReleaseTextureView(textureView, 10u);
    const auto secondId = registry.RegisterTextureView(textureView, kPreviousFrameOrStatic);

    EXPECT_TRUE(secondId.IsValid());
    EXPECT_NE(secondId.value, firstId.value);
    EXPECT_EQ(registry.GetEntryCountForTesting(), 2u);

    registry.ReleaseRetiredTextureViewsUpTo(10u);
    EXPECT_EQ(registry.GetEntryCountForTesting(), 1u);
    const auto entry = registry.Resolve(secondId);
    ASSERT_TRUE(entry.has_value());
    EXPECT_EQ(entry->textureView, textureView);
#else
    GTEST_SKIP() << "Requires NLS_ENABLE_TEST_HOOKS.";
#endif
}
