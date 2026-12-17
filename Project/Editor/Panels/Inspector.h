#pragma once

#include "Inspector/ComponentStructureUndo.h"
#include "Inspector/InspectorRegistry.h"
#include "Inspector/InspectorTypes.h"
#include "Inspector/InspectorValueField.h"
#include "UI/EditorDragAndDrop.h"
#include "Panels/ComponentSearchPanel.h"
#include "Serialization/SerializedProperty.h"
#include <UI/Controls/GenericMenu.h>
#include <UI/Controls/NumericField.h>
#include <UI/Panels/Panel.h>
#include <Math/Color.h>
#include <Math/Vector2.h>

#include <chrono>
#include <functional>
#include <optional>
#include <unordered_set>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

namespace NLS::Editor
{
class SerializedObject;
class ComponentEditor;
struct ComponentEditorRegistration;
class IconPainter;
struct EditorAssetDragPayload;

class Inspector final : public UI::Panel
{
public:
    /**
     * @brief Creates an independently lockable Inspector.
     * @param title Visible tab title.
     * @param opened Initial visibility.
     * @param iconPainter Optional editor icon service.
     * @param identity Stable layout key, defaulting to the original Inspector.
     */
    Inspector(const std::string& title, bool opened, IconPainter* iconPainter = nullptr, std::string identity = "inspector");
    ~Inspector() override;
    void Refresh();
    void SetEmbeddedTargets(InspectorTargetSet targets, std::string search);
    void SetPropertyCommitted(std::function<void(const PropertyNode&)> callback) { m_propertyCommitted = std::move(callback); }
    // Installed by the Editor host: opens the curve editor window for a curve property. Without
    // it a curve field stays a preview, the same fallback the object picker uses.
    void SetCurveEditorOpener(PropertyCurveEditorOpen opener) { m_curveEditorOpener = std::move(opener); }
    [[nodiscard]] bool IsLockable() const override { return true; }
    [[nodiscard]] uint32_t GetDataModeCount() const override { return 3u; }
    [[nodiscard]] std::string GetDataModeName(uint32_t index) const override;
    [[nodiscard]] uint32_t GetDataMode() const override;
    void OnDisplayWindowMenu(UI::GenericMenu& menu) override;
    bool CanExecuteComponentCommand(const std::string& id, int32_t componentId = 0) const;
    bool ExecuteComponentCommand(const std::string& id, int32_t componentId = 0);
    // Moves a component to a final index (0 is the Transform and never accepts a drop).
    bool MoveComponentToIndex(int32_t componentId, size_t destinationIndex);
    void SetInspectorMode(SerializedInspectorMode mode);
    std::unique_ptr<UI::UIElement> BuildContent(float width, float height) override;
    /// @brief Synchronizes selected objects, component editors and open property controls.
    void PrepareContent() override;

    // The Inspector accepts an asset drag on an object-reference field and assigns it through the
    // same staged property commit a picker uses. `localPosition` is panel-content space.
    DragVisualMode HandleExternalAssetDrag(const EditorAssetDragPayload* payload,
        Maths::Vector2 localPosition, bool delivered);
    // Scene objects dragged from the Hierarchy use the same drop zones and hover highlight.
    DragVisualMode HandleExternalSceneObjectDrag(const std::vector<InspectorTargetHandle>* targets,
        Maths::Vector2 localPosition, bool delivered);
    [[nodiscard]] bool HasExternalAssetDropTarget() const { return !m_externalAssetHoverPath.empty(); }

private:
    struct ArrayElementRow;
    struct ExternalAssetDropZone
    {
        Maths::Rect rect{};
        PropertyNode node;
        meta::Variant value;
        std::function<void(meta::Variant, uint64_t)> commit;
    };
    std::vector<ExternalAssetDropZone> m_externalAssetDropZones;
    std::string m_externalAssetHoverPath;
    void OnLockChanged(bool locked) override;
    void OnDataModeChanged(uint32_t previous, uint32_t mode) override;
    void UpdateTargets();
    SerializedObject* GetObject() const { return m_serialized.get(); }
    Engine::Component* ResolveComponent(int32_t componentId) const;
    // Resolves the registered custom editor for a component root; script components are matched by
    // their declared script type instead of the shared ScriptComponent reflection type.
    [[nodiscard]] std::optional<ComponentEditorRegistration> ResolveComponentEditorFor(const PropertyNode& componentNode) const;
    // One editor instance per component path and registration. Reusing it keeps OnEnable state and
    // staged previews alive across rebuilds; a registration change retires the old instance.
    [[nodiscard]] std::shared_ptr<ComponentEditor> EnsureComponentEditor(
        const PropertyNode& componentNode, const ComponentEditorRegistration& registration);
    // Runs OnInspectorGUI against the retained content cursor and appends its rows/buttons/messages.
    // Returns false when the component should keep the default field projection.
    bool AppendDefaultComponentBody(UI::UIElement& content, const PropertyNode& componentNode,
                                    const std::shared_ptr<ComponentEditor>& editor, const InspectorTargetSet& editorTargets,
                                    unsigned componentDepth, float& y, float width, bool componentAvailable);
    bool AppendComponentEditorBody(UI::UIElement& content, const PropertyNode& componentNode,
        unsigned depth, float& y, float width);
    [[nodiscard]] std::unique_ptr<UI::UIElement> BuildValueField(
        const PropertyNode& property, const meta::Variant& value, bool mixed,
        std::function<void(meta::Variant, uint64_t)> commit);
    /**
     * @brief Connects label dragging and context actions to the field's serialized edit.
     * @param label Property caption.
     * @param field Value control.
     * @param node Projected property with the full display path.
     * @param property Serialized values for mixed-axis detection.
     * @param value Snapshot for the current selection.
     * @param commit Write callback, empty for read-only fields.
     */
    void BindPropertyActions(UI::UIElement& label, UI::UIElement& field, const PropertyNode& node,
                             const SerializedProperty& property, const meta::Variant& value, const PropertyValueCommit& commit);
    void OpenColorPicker(std::string propertyPath, Maths::Vector2 anchor, meta::Variant value,
        bool mixed, bool showAlpha, bool hdr,
        std::function<void(meta::Variant, uint64_t)> commit);
    void AppendColorPicker(UI::UIElement& root, float width, float height);
    void OpenGradientPicker(std::string propertyPath, Maths::Vector2 anchor,
        const PropertyNode& property, meta::Variant value, bool mixed,
        PropertyValueCommit commit, PropertyColorPickerOpen colorPickerOpen);
    void AppendGradientPicker(UI::UIElement& root, float width, float height);
    void OpenObjectPicker(std::string propertyPath, Maths::Vector2 anchor, const PropertyNode& property,
        meta::Variant value, bool mixed, PropertyValueCommit commit);
    void AppendObjectPicker(UI::UIElement& root, float width, float height);
    void ChangeStaticFlags(const PropertyNode& node, int32_t mask, bool enabled, std::optional<bool> includeChildren = std::nullopt);
    void AppendStaticPopup(UI::UIElement& root, const PropertyNode& node, float width, float height);
    struct ArrayElementRow;
    void BeginArrayDrag(const std::string& arrayPath, const PropertyNode& arrayNode, size_t index,
        std::function<void(const std::vector<size_t>&, size_t)> move, float pointerY);
    void UpdateArrayDragPointer(float pointerY);
    void EndArrayDrag();
    [[nodiscard]] size_t ArrayDragInsertIndex() const;
    [[nodiscard]] static size_t ArrayInsertIndex(const std::vector<ArrayElementRow>& rows, float pointerY);
    void UpdateArraySelectionAfterMove(const std::string& arrayPath,
        const std::vector<size_t>& sourceIndices, size_t insert);
    // Array rows select elements and expose element commands from the row's context menu.
    // Selection is keyed by the array path so moving between arrays starts a fresh set.
    [[nodiscard]] bool IsArrayElementSelected(const std::string& arrayPath, size_t index) const;
    void SelectArrayElement(const std::string& arrayPath, size_t index, bool additive, bool range);
    void PruneArraySelection(const std::string& arrayPath, size_t size);
    // The context menu is retained by the panel; the mutation applier is captured from the append
    // pass so the menu keeps working across per-frame rebuilds.
    using ArrayMutationApplier =
        std::function<void(const std::function<bool(const SerializedProperty&)>&)>;
    void OpenArrayElementMenu(const std::string& arrayPath, const std::string& elementPath,
        const std::vector<size_t>& indices, size_t clickedIndex, size_t arraySize, bool canReorder,
        Maths::Vector2 anchor, ArrayMutationApplier apply);
    void AppendArrayElementMenu(UI::UIElement& root, float width, float height);
    // Component titlebars can be dragged to reorder them; the insertion line and destination index
    // mirror the array drag session.
    void BeginComponentDrag(int32_t componentId, float pointerY);
    void UpdateComponentDragPointer(float pointerY);
    void EndComponentDrag();
    [[nodiscard]] size_t ComponentDragInsertIndex() const;
    // Visible rows are always built; overscan rows are built only while the
    // current 5 ms frame budget lasts. Off-screen rows still advance y.
    [[nodiscard]] bool ShouldBuildRow(float y, float height) const;
    void ClearComponentEditors();

    struct ComponentEditorCacheEntry
    {
        std::shared_ptr<ComponentEditor> editor;
        std::string registration;
        bool inCurrentLayout = false;
    };

    struct ColorPickerSession
    {
        std::string propertyPath;
        Maths::Vector2 anchor{};
        Maths::Color value{};
        float hueDegrees = 0.0f;
        float saturation = 0.0f;
        float brightness = 0.0f;
        float brightnessMaximum = 1.0f;
        bool mixed = false;
        bool showAlpha = true;
        bool hdr = false;
        // Hex text is retained separately so an in-progress edit survives the picker rebuild and
        // slider changes reformat it from the committed colour.
        std::string hexText;
        bool eyedropperPicking = false;
        // The colour before picking started, restored when the pick is cancelled with Escape.
        Maths::Color eyedropperOriginalColor{};
        // True while the pick button itself is pressed; the click that completes a global pick must
        // not immediately re-arm the eyedropper.
        bool eyedropperPickButtonPressed = false;
        std::function<void(meta::Variant, uint64_t)> commit;
    };
    struct GradientPickerSession
    {
        std::string propertyPath;
        PropertyNode property;
        Maths::Vector2 anchor{};
        meta::Variant value;
        bool mixed = false;
        PropertyValueCommit commit;
        PropertyColorPickerOpen colorPickerOpen;
    };
    // Searchable object picker owned by the Inspector.
    struct ObjectPickerSession
    {
        enum class Page : uint8_t
        {
            Assets,
            Scene,
            Icons
        };
        std::string propertyPath;
        PropertyNode property;
        Maths::Vector2 anchor{};
        meta::Variant value;
        bool mixed = false;
        PropertyValueCommit commit;
        std::string search;
        Page page = Page::Assets;
        float scrollOffset = 0.0f;
        std::optional<Page> filteredPage;
        std::string filteredSearch;
        std::vector<size_t> matches;
        uint64_t catalogRevision = 0u;
        std::shared_ptr<uint64_t> iconRevision;
        struct Entry
        {
            std::string label;
            meta::Variant value;
            std::string iconId;
            std::optional<size_t> catalogIndex;
        };
        std::vector<Entry> commonEntries;
        std::vector<Entry> assetEntries;
        std::vector<Entry> sceneEntries;
    };
    // A numeric scrub in the reference style started by pressing the property label. The field lives in the
    // panel rather than on the label so the value survives the label being rebuilt each frame;
    // a full-panel transparent layer receives the moves until the pointer is released.
    struct NumericDragSession
    {
        UI::NumericField field;
        PropertyValueCommit commit;
        float lastX = 0.0f;
    };
    // Array elements are reordered by dragging their header row. Rows are captured in panel
    // coordinates while the content is built so the drag can resolve an insertion index without
    // hit-testing the rebuilt tree.
    struct ArrayElementRow
    {
        std::string arrayPath;
        size_t index = 0u;
        float panelTop = 0.0f;
        float height = 0.0f;
    };
    struct ArrayDragSession
    {
        std::string arrayPath;
        PropertyNode arrayNode;
        size_t sourceIndex = 0u;
        std::vector<size_t> sourceIndices;
        float startY = 0.0f;
        float currentY = 0.0f;
        bool dragging = false;
        std::vector<ArrayElementRow> rows;
        std::function<void(const std::vector<size_t>&, size_t)> move;
    };
    struct ArraySelectionState
    {
        std::string arrayPath;
        std::vector<size_t> indices;
        size_t anchor = 0u;
    };
    struct ArrayElementMenuSession
    {
        std::string arrayPath;
        std::string elementPath;
        std::vector<size_t> indices;
        size_t clickedIndex = 0u;
        size_t arraySize = 0u;
        bool canReorder = false;
        Maths::Vector2 anchor{};
        ArrayMutationApplier apply;
    };
    struct ComponentRow
    {
        int32_t componentId = 0;
        size_t index = 0u;
        float panelTop = 0.0f;
        float height = 0.0f;
    };
    struct ComponentDragSession
    {
        int32_t componentId = 0;
        size_t sourceIndex = 0u;
        float startY = 0.0f;
        float currentY = 0.0f;
        bool dragging = false;
        std::vector<ComponentRow> rows;
    };
    std::unordered_map<std::string, ComponentEditorCacheEntry> m_componentEditors;

    IconPainter* m_iconPainter = nullptr;
    InspectorTargetSet m_targets;
    ComponentSearchPanel m_componentPicker;
    std::shared_ptr<SerializedObject> m_serialized;
    std::optional<ComponentSnapshot> m_componentClipboard;
    meta::Variant m_propertyClipboard;
    std::string m_openPropertyMenuPath;
    Maths::Vector2 m_propertyMenuAnchor{};
    UI::GenericMenu m_propertyMenu;
    std::string m_search;
    std::string m_error;
    SerializedInspectorMode m_inspectorMode = SerializedInspectorMode::Normal;
    SerializedInspectorMode m_serializedMode = SerializedInspectorMode::Normal;
    std::unordered_set<std::string> m_collapsed;
    std::string m_openComponentMenu;
    UI::GenericMenu m_componentMenu;
    std::string m_componentMenuBuiltId;
    bool m_showSearch = false;
    UI::GenericMenu m_prefabOverridesMenu;
    bool m_openPrefabOverrides = false;
    bool m_prefabOverridesBuilt = false;
    int32_t m_componentTarget = 0;
    bool m_embedded = false;
    float m_scrollOffsetY = 0.0f;
    float m_scrollViewportHeight = 0.0f;
    std::chrono::steady_clock::time_point m_buildDeadline{};
    std::function<void(const PropertyNode&)> m_propertyCommitted;
    PropertyCurveEditorOpen m_curveEditorOpener;
    std::optional<ColorPickerSession> m_colorPicker;
    std::optional<GradientPickerSession> m_gradientPicker;
    std::optional<ObjectPickerSession> m_objectPicker;
    std::shared_ptr<uint64_t> m_referenceIconRevision;
    struct StaticPopup
    {
        size_t historyCursor;
        int32_t mask = 0;
        bool enabled = false;
    };
    std::optional<StaticPopup> m_staticPopup;
    std::optional<NumericDragSession> m_numericDrag;
    std::optional<ArrayDragSession> m_arrayDrag;
    std::vector<ArrayElementRow> m_arrayRows;
    std::optional<ArraySelectionState> m_arraySelection;
    std::optional<ArrayElementMenuSession> m_arrayElementMenu;
    UI::GenericMenu m_arrayElementMenuControl;
    bool m_arrayElementMenuBuilt = false;
    std::vector<ComponentRow> m_componentRows;
    std::optional<ComponentDragSession> m_componentDrag;
    // Set when a component header drag ends so the synthesized Click on the same frame does not fold.
    bool m_suppressComponentClick = false;
    // Set when a header drag ends so the synthesized Click on the same frame does not also fold.
    bool m_suppressArrayClick = false;
    float m_scrollRegionTop = 0.0f;
};
}
