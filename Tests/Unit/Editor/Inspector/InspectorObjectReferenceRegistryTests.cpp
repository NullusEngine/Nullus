#include "Tests/Support/ReflectionRuntimeTestFixture.h"

#include "Assets/AssetBrowserPresentation.h"
#include "Inspector/ObjectReferenceSupport.h"
#include <UI/Documents/UIResourceReference.h>

#include "Engine/Assets/AudioClip.h"
#include "Reflection/TestObject.h"
#include "Rendering/Resources/Texture2D.h"

#include <stdexcept>

namespace NLS::Tests
{
namespace
{
using NLS::Editor::FindObjectReferenceType;
using NLS::Editor::InspectorObjectReferenceTypeRegistration;
using NLS::Editor::IsCompatibleInspectorReferenceArtifact;
using NLS::Editor::IsSupportedInspectorObjectReferenceType;
using NLS::Editor::RegisterObjectReferenceType;
using NLS::Editor::UnregisterObjectReferenceType;
} // namespace

// The supported reference set used to be a closed list: adding a referenced
// asset type meant editing ObjectReferenceSupport.cpp. Registration now covers
// the gap, so a new type gets the shared picker without touching the engine.
TEST_F(ReflectionRuntimeTestFixture, RegisteredReferenceTypeJoinsTheSupportedSet)
{
    // A reflected pointer type the built-in helpers do not know about.
    const auto referenceType = meta::Type::GetFromName("NLS::meta::TestObject*");
    ASSERT_TRUE(referenceType.IsValid());
    EXPECT_FALSE(IsSupportedInspectorObjectReferenceType(referenceType));
    EXPECT_EQ(FindObjectReferenceType(referenceType), nullptr);

    InspectorObjectReferenceTypeRegistration registration;
    registration.type = referenceType;
    registration.artifactKind = NLS::Core::ArtifactType::Texture;
    registration.displayName = "Test Reference";
    RegisterObjectReferenceType(registration);

    EXPECT_TRUE(IsSupportedInspectorObjectReferenceType(referenceType)) << "registration must extend the set";
    ASSERT_NE(FindObjectReferenceType(referenceType), nullptr);
    EXPECT_EQ(FindObjectReferenceType(referenceType)->displayName, "Test Reference");

    // The artifact filter follows the declared kind, so the picker shows the
    // right assets and rejects the others.
    EXPECT_TRUE(IsCompatibleInspectorReferenceArtifact(referenceType, NLS::Core::ArtifactType::Texture));
    EXPECT_FALSE(IsCompatibleInspectorReferenceArtifact(referenceType, NLS::Core::ArtifactType::Mesh));

    EXPECT_TRUE(UnregisterObjectReferenceType(referenceType));
    EXPECT_FALSE(IsSupportedInspectorObjectReferenceType(referenceType)) << "removal must undo the registration";
    EXPECT_FALSE(UnregisterObjectReferenceType(referenceType)) << "a second removal reports that nothing was registered";
}

// Registering a type the built-in helpers already handle would let an
// extension silently take over its artifact compatibility, so it is refused.
TEST_F(ReflectionRuntimeTestFixture, BuiltinReferenceTypesCannotBeReregistered)
{
    const auto textureType = meta::Type::GetFromName("NLS::Render::Texture2D*");
    ASSERT_TRUE(textureType.IsValid());
    ASSERT_TRUE(IsSupportedInspectorObjectReferenceType(textureType));

    InspectorObjectReferenceTypeRegistration registration;
    registration.type = textureType;
    EXPECT_THROW(RegisterObjectReferenceType(registration), std::logic_error);
}

TEST_F(ReflectionRuntimeTestFixture, InvalidReferenceTypeIsRefused)
{
    InspectorObjectReferenceTypeRegistration registration;
    EXPECT_THROW(RegisterObjectReferenceType(registration), std::logic_error);
}
TEST_F(ReflectionRuntimeTestFixture, TexturePickerFiltersBeforeLoadingAndRejectsReusedCatalogRows)
{
    using namespace NLS::Editor;
    struct RestoreCatalog
    {
        std::vector<ObjectReferencePickerEntry> previous = GetObjectReferencePickerEntries();
        ~RestoreCatalog() { SetObjectReferencePickerEntries(std::move(previous)); }
    } restore;
    const auto first = Core::AssetId::New();
    const auto second = Core::AssetId::New();
    const auto texture = MakeEditorAssetDragPayload("Assets/A.png", first, "texture:main", Core::ArtifactType::Texture, false, true, true);
    const auto sprite = MakeEditorAssetDragPayload("Assets/A.png", first, "sprite:one", Core::ArtifactType::Sprite, false, true, true);
    const auto replacement = MakeEditorAssetDragPayload("Assets/B.png", second, "texture:main", Core::ArtifactType::Texture, false, true, true);
    SetObjectReferencePickerEntries({{"Sprite", sprite}, {"Texture", texture}});
    const auto revision = GetObjectReferencePickerEntriesRevision();
    EXPECT_EQ(GetInspectorAssetPickerIndices(NLS_TYPEOF(Render::Texture2D*)), std::vector<size_t>{1u});
    const auto type = NLS_TYPEOF(UI::UITextureReference);
    ASSERT_EQ(GetInspectorAssetPickerIndices(type), std::vector<size_t>{1u});
    meta::Variant selected(UI::UITextureReference{});
    ASSERT_TRUE(AssignInspectorAssetPickerEntry(selected, type, 1u, revision));
    EXPECT_EQ(selected.GetValue<UI::UITextureReference>().GetAssetId(), first);
    SetObjectReferencePickerEntries({{"Sprite", sprite}, {"Texture", replacement}});
    EXPECT_FALSE(AssignInspectorAssetPickerEntry(selected, type, 1u, revision));
    EXPECT_EQ(selected.GetValue<UI::UITextureReference>().GetAssetId(), first);
    const auto current = GetObjectReferencePickerEntriesRevision();
    EXPECT_FALSE(AssignInspectorAssetPickerEntry(selected, type, 2u, current));
    ASSERT_TRUE(AssignInspectorAssetPickerEntry(selected, type, 1u, current));
    EXPECT_EQ(selected.GetValue<UI::UITextureReference>().GetAssetId(), second);
    EXPECT_EQ(selected.GetValue<UI::UITextureReference>().GetSubAssetKey(), "texture:main");
}
TEST_F(ReflectionRuntimeTestFixture, InspectorTextureIconTracksTheBoundObjectIncludingItsSelector)
{
    const auto first = Core::AssetId::New();
    const auto second = Core::AssetId::New();
    const auto type = NLS_TYPEOF(UI::UITextureReference);
    meta::Variant value(UI::UITextureReference(first, "texture:main", "Assets/Sheet.png"));
    const auto current = Editor::GetInspectorTextureReference(value, type);
    EXPECT_EQ(current.guid, first.ToString());
    EXPECT_EQ(current.subAssetKey, "texture:main");
    value = UI::UITextureReference(second, "sprite:one", "Assets/Sheet.png");
    const auto rebound = Editor::GetInspectorTextureReference(value, type);
    EXPECT_EQ(rebound.guid, second.ToString());
    EXPECT_EQ(rebound.subAssetKey, "sprite:one");
    EXPECT_EQ(rebound.path, "Assets/Sheet.png");
    EXPECT_TRUE(Editor::GetInspectorTextureReference(value, NLS_TYPEOF(UI::UIFontReference)).Empty());
    value = UI::UITextureReference{};
    EXPECT_TRUE(Editor::GetInspectorTextureReference(value, type).Empty());
}
} // namespace NLS::Tests
