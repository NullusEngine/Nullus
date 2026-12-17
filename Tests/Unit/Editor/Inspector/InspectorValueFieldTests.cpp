#include "Inspector/InspectorValueField.h"

#include <Base/Guid.h>
#include <Base/Time/Hash128.h>
#include <Components/CameraComponent.h>
#include <GameObject.h>
#include <LayerMask.h>
#include <Math/Bounds.h>
#include <Math/BoundsInt.h>
#include <Math/Matrix4.h>
#include <Math/Quaternion.h>
#include <Math/Rect.h>
#include <Math/RectInt.h>
#include <Math/Vector2Int.h>
#include <Math/Vector3Int.h>
#include <Rendering/Geometry/BoundingSphere.h>
#include <Serialize/SerializedSpecialTypes.h>
#include <Serialize/SerializedEditorTypes.h>
#include <UI/Controls/CurveEditor.h>
#include <UI/Controls/CurveField.h>
#include <UI/Controls/Dropdown.h>
#include <UI/Controls/GradientField.h>
#include <UI/Controls/PropertyField.h>
#include <UI/Controls/SelectionControls.h>
#include <UI/Controls/TextField.h>
#include <UI/Controls/Toggle.h>
#include <UI/Rendering/UIDrawSnapshot.h>
#include <UI/Events/UIInputRouter.h>

#include <cmath>

#include <gtest/gtest.h>

namespace NLS::Tests
{
namespace
{
using namespace NLS::Editor;
using Kind = InspectorPropertyKind;

class InspectorValueFieldTests : public testing::Test
{
protected:
    PropertyNode node;
    meta::Variant written;
    uint64_t mask = 0;
    int writes = 0;
    PropertyValueCommit commit = [this](meta::Variant value, uint64_t bits)
    {
        written = std::move(value);
        mask = bits;
        ++writes;
    };

    template<class T>
    std::unique_ptr<UI::UIElement> Field(Kind kind, T value, bool mixed = false)
    {
        writes = 0;
        node.path = PropertyPath("field");
        node.kind = kind;
        const meta::Variant input(value);
        node.valueType = input.GetType();
        node.valueState = mixed ? PropertyValueState::Mixed : PropertyValueState::Valid;
        auto root = BuildInspectorValueField(node, input, mixed, commit);
        const float height = GetInspectorValueFieldHeight(node, input);
        UI::UILayoutParams layout;
        layout.mode = UI::UILayoutMode::Absolute;
        layout.size = {300.0f, height};
        root->SetLayout(layout);
        root->LayoutWith(layout.size);
        return root;
    }

    static void Edit(UI::UIElement& root, const std::string& path, const std::string& text)
    {
        auto* editor = dynamic_cast<UI::TextField*>(root.FindByName("field" + path + "/editor"));
        ASSERT_NE(editor, nullptr) << path;
        ASSERT_GT(editor->GetLayoutRect().width, 0);
        ASSERT_GT(editor->GetLayoutRect().height, 0);
        editor->SetText(text);
        UI::UIEvent event;
        event.type = UI::UIEventType::ValueChanged;
        event.target = event.currentTarget = editor;
        editor->InvokeEventListeners(event, false);
    }

    static void Click(UI::UIElement& root, UI::UIElement& target)
    {
        const auto& rect = target.GetLayoutRect();
        Maths::Vector2 point{rect.x + rect.width / 2, rect.y + rect.height / 2};
        for (auto* parent = target.GetParent(); parent; parent = parent->GetParent())
            point += Maths::Vector2{parent->GetLayoutRect().x, parent->GetLayoutRect().y} - parent->GetScrollOffset();
        ASSERT_EQ(root.HitTest(point), &target) << target.GetName();
        UI::UIInputRouter router;
        router.SetRoot(&root);
        ASSERT_TRUE(router.DispatchPointer(UI::UIEventType::PointerDown, point));
        ASSERT_TRUE(router.DispatchPointer(UI::UIEventType::PointerUp, point));
    }

    template<class T>
    void Scalar(Kind kind)
    {
        SCOPED_TRACE(static_cast<int>(kind));
        auto root = Field(kind, T{1});
        Edit(*root, "", "2 * 5 + 1");
        ASSERT_EQ(writes, 1);
        ASSERT_EQ(written.GetType(), NLS_TYPEOF(T));
        EXPECT_EQ(written.GetValue<T>(), T{11});
        EXPECT_EQ(mask, ~0ull);
        Edit(*root, "", "1 / 0");
        EXPECT_EQ(writes, 1);
    }

    template<class T, class Read>
    void ChangeComponent(Kind kind, T value, const char* path, size_t index, Read read)
    {
        SCOPED_TRACE(path);
        auto root = Field(kind, value);
        Edit(*root, path, "7");
        ASSERT_EQ(writes, 1);
        ASSERT_EQ(written.GetType(), NLS_TYPEOF(T));
        EXPECT_EQ(mask, uint64_t{1} << index);
        EXPECT_NEAR(read(written.GetValue<T>()), 7.0, 0.001);
    }
};

TEST_F(InspectorValueFieldTests, NumbersKeepTheDeclaredWidthAndRejectInvalidExpressions)
{
    Scalar<int8_t>(Kind::SignedInteger8);
    Scalar<uint8_t>(Kind::UnsignedInteger8);
    Scalar<int16_t>(Kind::SignedInteger16);
    Scalar<uint16_t>(Kind::UnsignedInteger16);
    Scalar<int32_t>(Kind::SignedInteger32);
    Scalar<uint32_t>(Kind::UnsignedInteger32);
    Scalar<int64_t>(Kind::SignedInteger64);
    Scalar<uint64_t>(Kind::UnsignedInteger64);
    Scalar<float>(Kind::Float);
    Scalar<double>(Kind::Double);
    auto wide = Field(Kind::UnsignedInteger64, uint64_t{0});
    Edit(*wide, "", "18446744073709551615");
    ASSERT_EQ(writes, 1);
    EXPECT_EQ(written.GetValue<uint64_t>(), UINT64_MAX);
}

TEST_F(InspectorValueFieldTests, ToggleStringCharacterAndReadOnly)
{
    auto toggle = Field(Kind::Boolean, false);
    Click(*toggle, *toggle);
    ASSERT_EQ(writes, 1);
    EXPECT_TRUE(written.GetValue<bool>());
    node.metadata.multiline = true;
    auto text = Field(Kind::String, std::string("before"));
    EXPECT_EQ(text->GetLayoutRect().height, 72);
    Edit(*text, "", "line 1\nline 2");
    ASSERT_EQ(writes, 1);
    EXPECT_EQ(written.GetValue<std::string>(), "line 1\nline 2");
    node.metadata = {};
    auto character = Field(Kind::Character, uint16_t{65});
    Edit(*character, "", "\xE4\xB8\xAD");
    ASSERT_EQ(writes, 1);
    EXPECT_EQ(written.GetValue<uint16_t>(), 0x4e2d);
    Edit(*character, "", "AB");
    EXPECT_EQ(writes, 1);
    Edit(*character, "", "");
    EXPECT_EQ(written.GetValue<uint16_t>(), 0);
    node.metadata.readOnly = true;
    auto locked = Field(Kind::Boolean, true);
    EXPECT_FALSE(locked->GetStyle().enabled);
    EXPECT_EQ(locked->HitTest({4, 4}), nullptr);
    EXPECT_EQ(writes, 0);
}

TEST_F(InspectorValueFieldTests, VectorAndGeometryEditsReportOnlyTheChangedComponent)
{
    ChangeComponent(Kind::Vector2, Maths::Vector2{}, "/Y", 1, [](const auto& v)
                    { return v.y; });
    ChangeComponent(Kind::Vector3, Maths::Vector3{}, "/Z", 2, [](const auto& v)
                    { return v.z; });
    ChangeComponent(Kind::Vector4, Maths::Vector4{}, "/W", 3, [](const auto& v)
                    { return v.w; });
    ChangeComponent(Kind::Vector2Int, Maths::Vector2Int{}, "/X", 0, [](const auto& v)
                    { return v.x; });
    ChangeComponent(Kind::Vector3Int, Maths::Vector3Int{}, "/Y", 1, [](const auto& v)
                    { return v.y; });
    ChangeComponent(Kind::Quaternion, Maths::Quaternion::Identity, "/X", 0, [](const auto& q)
                    { return Maths::Quaternion::EulerAngles(q).x; });
    ChangeComponent(Kind::Rect, Maths::Rect{}, "/W", 2, [](const auto& v)
                    { return v.width; });
    ChangeComponent(Kind::RectInt, Maths::RectInt{}, "/H", 3, [](const auto& v)
                    { return v.height; });
    ChangeComponent(Kind::Bounds, Maths::Bounds{}, "/Size Z", 5, [](const auto& v)
                    { return v.size.z; });
    ChangeComponent(Kind::BoundsInt, Maths::BoundsInt{}, "/Position Y", 1, [](const auto& v)
                    { return v.position.y; });
    ChangeComponent(Kind::BoundingSphere, Render::BoundingSphere{}, "/Radius", 3, [](const auto& v)
                    { return v.radius; });
    ChangeComponent(Kind::Matrix, Maths::Matrix4::Identity, "/M32", 14, [](const auto& v)
                    { return v.data[14]; });
}

TEST_F(InspectorValueFieldTests, HdrAlphaAndRgbStorageStayDistinct)
{
    node.metadata.colorHdr = true;
    auto rgba = Field(Kind::Color, Maths::Color{0.1f, 0.2f, 0.3f, 0.4f});
    Edit(*rgba, "/R", "3");
    ASSERT_EQ(writes, 1);
    EXPECT_FLOAT_EQ(written.GetValue<Maths::Color>().r, 3);
    Edit(*rgba, "/A", "4");
    EXPECT_FLOAT_EQ(written.GetValue<Maths::Color>().a, 1);
    EXPECT_EQ(mask, 8u);
    node.metadata.colorUsage = true;
    node.metadata.colorHdr = false;
    auto rgb = Field(Kind::Vector3, Maths::Vector3{0.1f, 0.2f, 0.3f});
    EXPECT_EQ(rgb->FindByName("field/A"), nullptr);
    Edit(*rgb, "/G", "2");
    ASSERT_EQ(writes, 1);
    EXPECT_EQ(mask, 2u);
    const auto color = written.GetValue<Maths::Vector3>();
    EXPECT_FLOAT_EQ(color.x, 0.1f);
    EXPECT_FLOAT_EQ(color.y, 1);
    EXPECT_FLOAT_EQ(color.z, 0.3f);
}

TEST_F(InspectorValueFieldTests, EnumButtonsFlagsAndTypedChoices)
{
    using Mode = Engine::CameraComponent::ECameraClearMode;
    node.metadata.enumButtons = true;
    node.metadata.enumObsoleteNames = {"NOTHING"};
    auto buttons = Field(Kind::Enum, Mode::SKYBOX);
    auto* strip = buttons->FindByName("field/strip");
    ASSERT_NE(strip, nullptr);
    ASSERT_EQ(strip->GetChildren().size(), 3u);
    auto* option = buttons->FindByName("Solid Color");
    ASSERT_NE(option, nullptr);
    EXPECT_EQ(option->GetText(), "Solid Color");
    Click(*buttons, *option);
    ASSERT_EQ(writes, 1);
    EXPECT_EQ(written.GetValue<Mode>(), Mode::SOLID_COLOR);
    node.metadata.enumButtons = false;
    auto flags = Field(Kind::Flags, Mode::SOLID_COLOR);
    auto* list = dynamic_cast<UI::Dropdown*>(flags->FindByName("field/dropdown"));
    ASSERT_NE(list, nullptr);
    EXPECT_EQ(list->GetSelectedText(), "Solid Color");
    EXPECT_EQ(list->GetItems().size(), 3u);
    node.choices = {{"2", "Two", {}, true, meta::Variant(int32_t{2})}, {"4", "Four", {}, true, meta::Variant(int32_t{4})}};
    auto choices = Field(Kind::Choice, int32_t{4});
    auto* choiceDropdown = dynamic_cast<UI::Dropdown*>(choices->FindByName("field/dropdown"));
    ASSERT_NE(choiceDropdown, nullptr);
    EXPECT_EQ(choiceDropdown->GetSelectedText(), "Four");
}

TEST_F(InspectorValueFieldTests, IdentifiersRejectInvalidInputAndLoadableIdsClear)
{
    const auto guid = Guid::New();
    auto id = Field(Kind::Guid, Guid::Empty());
    Edit(*id, "", "invalid");
    EXPECT_EQ(writes, 0);
    Edit(*id, "", guid.ToString());
    ASSERT_EQ(writes, 1);
    EXPECT_EQ(written.GetValue<Guid>(), guid);
    auto hash = Field(Kind::Hash128, Hash128{});
    Edit(*hash, "", "0123456789abcdef0123456789abcdef");
    ASSERT_EQ(writes, 1);
    EXPECT_EQ(written.GetValue<Hash128>().ToString(), "0123456789abcdef0123456789abcdef");
    auto entity = Field(Kind::EntityId, Engine::EntityId{});
    Edit(*entity, "", "42:3");
    ASSERT_EQ(writes, 1);
    EXPECT_EQ(written.GetValue<Engine::EntityId>().ToString(), "42:3");
    Engine::LoadableSceneId scene;
    scene.sceneGuid = guid;
    auto sceneField = Field(Kind::LoadableSceneId, scene);
    auto* clear = sceneField->FindByName("field/clear");
    ASSERT_NE(clear, nullptr);
    Click(*sceneField, *clear);
    ASSERT_EQ(writes, 1);
    EXPECT_FALSE(written.GetValue<Engine::LoadableSceneId>().IsValid());
    Engine::LoadableObjectId object;
    object.guid = guid;
    object.localIdentifierInFile = 17;
    auto objectField = Field(Kind::LoadableObjectId, object);
    clear = objectField->FindByName("field/clear");
    ASSERT_NE(clear, nullptr);
    Click(*objectField, *clear);
    ASSERT_EQ(writes, 1);
    EXPECT_FALSE(written.GetValue<Engine::LoadableObjectId>().IsValid());
}

TEST_F(InspectorValueFieldTests, ReferencesPreserveTheirTypeAndRejectMalformedJson)
{
    auto exposed = Field(Kind::ObjectReference, Engine::ExposedReference{});
    Edit(*exposed, "/exposedName", "Anchor");
    ASSERT_EQ(writes, 1);
    EXPECT_EQ(written.GetValue<Engine::ExposedReference>().exposedName, "Anchor");
    Engine::ManagedReference reference;
    reference.typeName = "Settings";
    reference.json = "{";
    auto managed = Field(Kind::ManagedReference, reference);
    Edit(*managed, "/data", "{bad");
    EXPECT_EQ(writes, 0);
    Edit(*managed, "/data", "{}");
    ASSERT_EQ(writes, 1);
    EXPECT_EQ(written.GetValue<Engine::ManagedReference>().json, "{}");
    EXPECT_EQ(written.GetValue<Engine::ManagedReference>().typeName, "Settings");
}

TEST_F(InspectorValueFieldTests, MasksExposeEveryLayerAndReflectMixedSelections)
{
    auto layers = Field(Kind::LayerMask, Engine::LayerMask{UINT32_MAX});
    auto* maskField = dynamic_cast<UI::Dropdown*>(layers.get());
    ASSERT_NE(maskField, nullptr);
    EXPECT_EQ(maskField->GetSelectedText(), "Everything");
    ASSERT_EQ(maskField->GetItems().size(), 34u);
    EXPECT_TRUE(maskField->GetOptions().checkedRows[33]);
    auto rendering = Field(Kind::RenderingLayerMask, Engine::RenderingLayerMask{0}, true);
    auto* mixed = dynamic_cast<UI::Dropdown*>(rendering.get());
    ASSERT_NE(mixed, nullptr);
    EXPECT_EQ(mixed->GetSelectedText(), "Mixed");
    EXPECT_EQ(mixed->GetItems().size(), 34u);
}

TEST_F(InspectorValueFieldTests, CurveAndGradientKeysCanBeEditedAndAdded)
{
    Engine::AnimationCurve curve;
    curve.keys.push_back({});
    UI::CurveData openedCurve;
    std::function<void(const UI::CurveData&)> openedChanged;
    int opens = 0;
    const PropertyCurveEditorOpen opener = [&](std::string, const PropertyNode&, UI::CurveData received, bool,
        std::function<void(const UI::CurveData&)> onChanged)
    {
        openedCurve = received;
        openedChanged = std::move(onChanged);
        ++opens;
    };
    node.path = PropertyPath("field");
    node.kind = Kind::AnimationCurve;
    const meta::Variant input(curve);
    node.valueType = input.GetType();
    node.valueState = PropertyValueState::Valid;
    writes = 0;
    auto graph = BuildInspectorValueField(node, input, false, commit, {}, {}, {}, opener);
    auto* curveField = dynamic_cast<UI::CurveField*>(graph.get());
    ASSERT_NE(curveField, nullptr);
    EXPECT_NE(graph->FindByName("field/curve-preview"), nullptr);
    ASSERT_EQ(curveField->GetOptions().curve.keys.size(), 1u);
    curveField->OnOpenEditor();
    ASSERT_EQ(opens, 1);
    ASSERT_EQ(openedCurve.keys.size(), 1u);
    openedCurve.keys[0].value[0] = 0.625f;
    UI::CurveKey added;
    added.time = 1.0;
    added.value[0] = 0.25f;
    openedCurve.keys.push_back(added);
    openedChanged(openedCurve);
    ASSERT_EQ(writes, 1);
    EXPECT_FLOAT_EQ(written.GetValue<Engine::AnimationCurve>().keys[0].value, 0.625f);
    EXPECT_EQ(written.GetValue<Engine::AnimationCurve>().keys.size(), 2u);

    Engine::Gradient gradient;
    gradient.colorKeys.push_back({Maths::Color{1, 0, 0, 1}, 0.0f});
    gradient.alphaKeys.push_back({1, 1});
    auto preview = Field(Kind::Gradient, gradient);
    EXPECT_NE(dynamic_cast<UI::GradientField*>(preview.get()), nullptr);
    auto picker = BuildInspectorGradientPickerContent(node, meta::Variant(gradient), false, commit);
    UI::UILayoutParams layout;
    layout.mode = UI::UILayoutMode::Absolute;
    layout.size = {320, 132};
    picker->SetLayout(layout);
    picker->LayoutWith(layout.size);
    Edit(*picker, "/gradient-editor/Color Key 0 G", "0.25");
    ASSERT_EQ(writes, 1);
    EXPECT_FLOAT_EQ(written.GetValue<Engine::Gradient>().colorKeys[0].color.g, 0.25f);
    auto* add = picker->FindByName("field/gradient-editor/add-alpha-key");
    ASSERT_NE(add, nullptr);
    Click(*picker, *add);
    EXPECT_EQ(written.GetValue<Engine::Gradient>().alphaKeys.size(), 2u);
}

TEST_F(InspectorValueFieldTests, CurvePreviewUsesTheEditorBackgroundAndDenseSamples)
{
    // The curve preview is a non-interactive CurveEditor in the popup curve-editor
    // background, sampled densely enough that a steep segment reads as a curve rather than a
    // staircase of bars -- the same paint the editor window shows at full size.
    Engine::AnimationCurve curve;
    Engine::AnimationCurveKeyframe first;
    first.time = 0.0f;
    first.value = 0.0f;
    Engine::AnimationCurveKeyframe second;
    second.time = 1.0f;
    second.value = 1.0f;
    curve.keys.push_back(first);
    curve.keys.push_back(second);
    auto graph = Field(Kind::AnimationCurve, curve);
    auto* preview = graph->FindByName("field/curve-preview");
    ASSERT_NE(preview, nullptr);
    EXPECT_NE(dynamic_cast<UI::CurveEditor*>(preview), nullptr);

    UI::UIDrawSnapshot snapshot;
    graph->BuildDrawSnapshot(snapshot);
    // 160 samples become 159 segment batches over the background fill.
    EXPECT_GE(snapshot.batches.size(), 160u);
    bool sawBackground = false;
    for (const auto& vertex : snapshot.vertices)
    {
        if (std::abs(vertex.color[0] - 0.137f) < 0.001f && std::abs(vertex.color[1] - 0.137f) < 0.001f &&
            std::abs(vertex.color[2] - 0.137f) < 0.001f)
            sawBackground = true;
    }
    EXPECT_TRUE(sawBackground);
}

TEST_F(InspectorValueFieldTests, GradientPreviewSamplesDenselyEnoughToReadAsContinuous)
{
    Engine::Gradient gradient;
    gradient.colorKeys.push_back({Maths::Color{1, 0, 0, 1}, 0.0f});
    gradient.colorKeys.push_back({Maths::Color{0, 0, 1, 1}, 1.0f});
    gradient.alphaKeys.push_back({1, 1});
    auto preview = Field(Kind::Gradient, gradient);
    ASSERT_NE(dynamic_cast<UI::GradientField*>(preview.get()), nullptr);

    UI::UIDrawSnapshot snapshot;
    preview->BuildDrawSnapshot(snapshot);
    // One quad per sample segment across the bar.
    EXPECT_GE(snapshot.batches.size(), 64u);
}
} // namespace
} // namespace NLS::Tests
