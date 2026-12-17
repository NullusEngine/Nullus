#include "Panels/UIDocumentDesigner.h"
#include "Panels/EditorPanelPrimitives.h"

#include "Inspector/PropertyTypeTraits.h"
#include "UI/RetainedEditorForm.h"
#include <Core/ServiceLocator.h>
#include <UI/Controls/TextField.h>
#include <UI/Core/IdentityScope.h>
#include <UI/Documents/NxmlTypeRegistry.h>
#include <UI/Documents/NxmlWriter.h>
#include <UI/Styling/NSSWriter.h>
#include <UI/Rendering/UiPaintContext.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cctype>
#include <map>
#include <set>
#include <sstream>
#include <functional>
#include <utility>

namespace NLS::Editor
{
namespace
{
using UI::VisualElementAsset;
using Rect = Maths::Rect;
using Vec2 = Maths::Vector2;
using UI::UIElement;

EditorUndoService* Undo()
{
    return Core::ServiceLocator::Contains<EditorUndoService>() ? &NLS_SERVICE(EditorUndoService) : nullptr;
}

Rect SurfaceRect(const UIElement& element)
{
    auto result = element.GetLayoutRect();
    for (auto* parent = element.GetParent(); parent; parent = parent->GetParent())
    {
        const auto& bounds = parent->GetLayoutRect();
        result.x += bounds.x - parent->GetScrollOffset().x;
        result.y += bounds.y - parent->GetScrollOffset().y;
    }
    return result;
}

const UIElement* HitElement(const UIElement& root, Vec2 point)
{
    if (!root.GetStyle().visible || !UI::ContainsPoint(root.GetLayoutRect(), point)) return nullptr;
    const auto rect = root.GetLayoutRect();
    point -= Vec2{rect.x, rect.y};
    point += root.GetScrollOffset();
    const auto& children = root.GetChildren();
    for (auto item = children.rbegin(); item != children.rend(); ++item)
        if (*item)
            if (const auto* hit = HitElement(**item, point)) return hit;
    return &root;
}

class PreviewElement final : public UIElement
{
public:
    using Paint = std::function<void(UI::UiPaintContext&, Rect)>;
    explicit PreviewElement(Paint paint) : UIElement(UI::UIElementType::Panel, "document-preview"), m_paint(std::move(paint)) {}

protected:
    void OnPaint(UI::UiPaintContext& context) const override
    {
        m_paint(context, context.ToSurface(GetLayoutRect()));
    }

private:
    Paint m_paint;
};

void AppendPreview(UI::UiPaintContext& context, const UI::UIDrawSnapshot& preview, Rect viewport, Vec2 origin, float scale)
{
    auto& output = context.Snapshot();
    const auto firstVertex = static_cast<uint32_t>(output.vertices.size());
    const auto firstIndex = static_cast<uint32_t>(output.indices.size());
    const auto firstBatch = static_cast<uint32_t>(output.batches.size());
    const float right = viewport.x + viewport.width;
    const float bottom = viewport.y + viewport.height;
    const auto viewportClip = output.AddClip({viewport.x, viewport.y, right, bottom});
    std::vector<uint32_t> clips;
    clips.reserve(preview.clips.size());
    for (const auto& clip : preview.clips)
    {
        const float left = std::clamp(origin.x + scale * clip.left, viewport.x, right);
        const float top = std::clamp(origin.y + scale * clip.top, viewport.y, bottom);
        clips.push_back(output.AddClip({left, top, std::clamp(origin.x + scale * clip.right, left, right),
            std::clamp(origin.y + scale * clip.bottom, top, bottom)}));
    }
    const auto remap = [&](uint32_t clip) { return clip < clips.size() ? clips[clip] : viewportClip; };
    const auto maskBases = UI::AppendMaskData(output, preview);
    for (size_t layerIndex = maskBases.layerBase; layerIndex < output.maskLayers.size(); ++layerIndex)
    {
        auto& layer = output.maskLayers[layerIndex];
        const float layerLeft = origin.x + scale * layer.rect.left;
        const float layerTop = origin.y + scale * layer.rect.top;
        layer.rect = { layerLeft, layerTop, origin.x + scale * layer.rect.right,
            origin.y + scale * layer.rect.bottom };
        layer.cornerRadii = { layer.cornerRadii.x * scale, layer.cornerRadii.y * scale,
            layer.cornerRadii.z * scale, layer.cornerRadii.w * scale };
        layer.softness *= scale;
    }
    for (auto vertex : preview.vertices)
    {
        vertex.position[0] = origin.x + scale * vertex.position[0];
        vertex.position[1] = origin.y + scale * vertex.position[1];
        output.vertices.push_back(vertex);
    }
    output.indices.insert(output.indices.end(), preview.indices.begin(), preview.indices.end());
    for (auto batch : preview.batches)
    {
        batch.firstVertex += firstVertex;
        batch.firstIndex += firstIndex;
        batch.clipIndex = remap(batch.clipIndex);
        batch.maskStackIndex = UI::RemapMaskStackIndex(batch.maskStackIndex, maskBases.stackBase);
        output.batches.push_back(batch);
    }
    for (auto run : preview.textRuns)
    {
        run.x = origin.x + scale * run.x;
        run.y = origin.y + scale * run.y;
        run.width *= scale;
        run.height *= scale;
        run.fontSize *= scale;
        run.fontPixelSize = static_cast<uint16_t>(std::clamp(std::lround(run.fontSize), 1l, 65535l));
        run.clipIndex = remap(run.clipIndex);
        run.batchAnchor += firstBatch;
        run.maskStackIndex = UI::RemapMaskStackIndex(run.maskStackIndex, maskBases.stackBase);
        output.textRuns.push_back(std::move(run));
    }
    output.diagnostics.maskLayerCount = static_cast<uint32_t>(output.maskLayers.size());
    output.diagnostics.maskStackCount = static_cast<uint32_t>(output.maskStacks.size());
}

Vec2 DocumentOrigin(Rect rect, Vec2 reference, float scale, Vec2 pan)
{
    return {rect.x + (rect.width - reference.x * scale) / 2 + pan.x,
        rect.y + (rect.height - reference.y * scale) / 2 + pan.y};
}

float DocumentScale(Rect rect, Vec2 reference, float zoom)
{
    return std::max(0.001f, std::min(rect.width / reference.x, rect.height / reference.y) * zoom);
}

const std::array nudgeCommands{
    std::pair{"nudge-left", Vec2{-1, 0}}, std::pair{"nudge-right", Vec2{1, 0}},
    std::pair{"nudge-up", Vec2{0, -1}}, std::pair{"nudge-down", Vec2{0, 1}}};
}

UIDocumentDesigner::UIDocumentDesigner(const std::string& title, bool opened)
    : UI::Panel({.name = title, .identity = "ui-designer", .dock = UI::EPanelDock::Center, .opened = opened})
{
}

void UIDocumentDesigner::OnOpenChanged(bool opened)
{
    if (!opened) CancelGesture();
}

bool UIDocumentDesigner::OpenDocument(const std::filesystem::path& path)
{
    if (path.empty()) return false;
    Open();
    Focus();
    std::error_code error;
    if (m_model.IsLoaded() && std::filesystem::equivalent(m_model.GetPath(), path, error)) return true;
    if (m_model.IsDirty()) { m_pendingPath = path; return true; }
    return LoadDocument(path);
}

bool UIDocumentDesigner::LoadDocument(const std::filesystem::path& path)
{
    MarkContentDirty();
    CancelGesture();
    if (!m_model.Load(path) && !m_model.IsLoaded()) return false;
    std::error_code error;
    if (!std::filesystem::equivalent(m_model.GetPath(), path, error))
    {
        m_status = "Could not open " + path.string();
        return false;
    }
    m_openPath = path.string();
    m_preview.reset();
    m_previewRevision = 0;
    m_collapsed.clear();
    m_pan = {};
    m_zoom = 1;
    m_pendingPath.clear();
    m_externalChange = false;
    m_lastWriteTime = std::filesystem::last_write_time(path, error);
    m_hasLastWriteTime = !error;
    m_status.clear();
    return true;
}

bool UIDocumentDesigner::SaveDocument()
{
    if (m_externalChange)
    {
        m_status = "The source file changed on disk. Reload it before saving.";
        return false;
    }
    if (!m_model.Save())
    {
        m_status = "Could not save the UI document.";
        return false;
    }
    std::error_code error;
    m_lastWriteTime = std::filesystem::last_write_time(m_model.GetPath(), error);
    m_hasLastWriteTime = !error;
    m_status.clear();
    return true;
}

void UIDocumentDesigner::PollExternalChanges()
{
    const auto now = std::chrono::steady_clock::now();
    if (!m_model.IsLoaded() || !m_hasLastWriteTime || now < m_nextExternalCheck) return;
    m_nextExternalCheck = now + std::chrono::milliseconds(500);
    std::error_code error;
    const auto current = std::filesystem::last_write_time(m_model.GetPath(), error);
    if (!error && current != m_lastWriteTime) m_externalChange = true;
}

void UIDocumentDesigner::UpdatePreview()
{
    if (m_previewRevision == m_model.GetDocumentRevision() && m_preview) return;
    m_previewRevision = m_model.GetDocumentRevision();
    m_cachedSource = SourceView::Closed;
    m_preview.reset();
    if (!m_model.BuildRuntimeDocument(m_previewDocument)) return;
    m_preview = m_previewDocument.Instantiate();
    const auto size = m_previewDocument.GetRootAsset().layout.size;
    m_referenceSize = {size.x > 0 ? size.x : 1920.0f, size.y > 0 ? size.y : 1080.0f};
    if (m_preview) m_preview->UpdateLayout(m_referenceSize);
}

void UIDocumentDesigner::CancelGesture()
{
    if (m_dragging) m_model.CancelTransaction();
    m_dragging = false;
    m_dragNode.clear();
}

bool UIDocumentDesigner::IsCommandEnabled(const std::string& id) const
{
    if (id == "cancel") return m_dragging || !m_pendingPath.empty() || m_renaming;
    if (id == "undo" || id == "redo")
    {
        auto* undo = Undo();
        return m_dragging || (undo && (id == "undo" ? undo->CanUndo() : undo->CanRedo()));
    }
    if (m_dragging || !m_model.IsLoaded()) return false;
    if (id == "save") return m_model.IsDirty() && !m_model.HasErrors() && !m_externalChange;
    if (id == "paste") return !m_clipboard.empty();
    if (id == "duplicate" || id == "delete" || id == "rename" || id == "copy" || id == "frame-selection" || id.starts_with("nudge-"))
        return !m_model.GetSelectedNodes().empty();
    return id == "revert" || id == "frame-all" || id.starts_with("zoom-");
}

bool UIDocumentDesigner::ExecuteCommand(const std::string& id)
{
    if (!IsCommandEnabled(id)) return false;
    if (id == "cancel") { CancelGesture(); m_pendingPath.clear(); m_renaming = false; return true; }
    if (id == "undo" || id == "redo")
    {
        if (m_dragging) { CancelGesture(); return true; }
        auto* undo = Undo();
        return undo && (id == "undo" ? undo->RequestUndo() : undo->RequestRedo()).Succeeded();
    }
    if (id == "save") return SaveDocument();
    if (id == "revert")
    {
        if (m_model.IsDirty()) { m_pendingPath = m_model.GetPath(); return true; }
        const auto path = m_model.GetPath();
        return LoadDocument(path);
    }
    if (id == "rename") { m_renaming = true; return true; }
    if (id == "copy") { m_clipboard = m_model.SerializeNode(m_model.GetSelectedNodeGuid()); return !m_clipboard.empty(); }
    if (id == "paste")
    {
        auto parent = m_model.GetSelectedNodeGuid();
        if (parent.empty()) parent = m_model.GetRootGuid();
        return m_model.PasteNode(parent, m_model.GetChildCount(parent), m_clipboard);
    }
    if (id == "frame-all" || id == "zoom-100")
    {
        m_zoom = id == "frame-all" ? 1.0f : 1.0f / DocumentScale(m_viewport, m_referenceSize, 1.0f);
        m_pan = {};
        return true;
    }
    if (id == "frame-selection")
    {
        const auto* node = m_model.GetSelectedNode();
        const auto* element = node && m_preview ? m_preview->GetElement(node->nodeGuid) : nullptr;
        if (!element || m_viewport.width <= 0 || m_viewport.height <= 0)
            return false;
        const auto box = SurfaceRect(*element);
        const auto fit = DocumentScale(m_viewport, m_referenceSize, 1.0f);
        const auto scale = (std::min)(m_viewport.width / (std::max)(box.width + 32, 1.0f),
                                      m_viewport.height / (std::max)(box.height + 32, 1.0f));
        m_zoom = std::clamp(scale / fit, 0.1f, 16.0f);
        m_pan = Vec2{(m_referenceSize.x - box.width) * 0.5f - box.x,
                     (m_referenceSize.y - box.height) * 0.5f - box.y}
                * (fit * m_zoom);
        return true;
    }
    if (id == "zoom-in" || id == "zoom-out")
    {
        m_zoom = std::clamp(m_zoom * (id == "zoom-in" ? 1.25f : 0.8f), 0.1f, 16.0f);
        return true;
    }
    auto selected = m_model.GetSelectedNodes();
    const bool duplicate = id == "duplicate";
    const bool remove = id == "delete";
    const auto key = id.ends_with("-fast") ? std::string_view(id).substr(0, id.size() - 5) : std::string_view(id);
    const auto nudge = std::find_if(nudgeCommands.begin(), nudgeCommands.end(), [key](const auto& entry) { return key == entry.first; });
    if (!duplicate && !remove && nudge == nudgeCommands.end()) return false;
    m_model.BeginTransaction(duplicate ? "Duplicate UI elements" : remove ? "Delete UI elements" : "Nudge UI elements");
    bool changed = false;
    for (const auto& node : selected)
    {
        if (duplicate) changed |= m_model.DuplicateNode(node);
        else if (remove) changed |= m_model.RemoveNode(node);
        else
        {
            const auto delta = nudge->second * (id.ends_with("-fast") ? 10.0f : 1.0f);
            changed |= m_model.NudgeNode(node, delta.x, delta.y);
        }
    }
    m_model.EndTransaction();
    return changed;
}

std::unique_ptr<UIElement> UIDocumentDesigner::BuildHierarchy(float width, float height)
{
    RetainedEditorForm form("hierarchy", width, height);
    if (const auto* root = m_model.GetDocument().GetRoot())
    {
        const auto walk = [&](auto&& self, const VisualElementAsset& node, unsigned depth) -> void {
            if (!node.nodeGuid.IsValid()) return;
            const auto id = node.nodeGuid.ToString();
            const bool expandable = !node.children.empty();
            const bool open = !m_collapsed.contains(id);
            std::string title(std::min(depth, 8u) * 2, ' ');
            title += node.name.empty() ? node.xmlType : node.name;
            const auto& selected = m_model.GetSelectedNodes();
            form.Button("node/" + id, std::move(title), [this, id] { m_model.SelectNode(id); },
                std::find(selected.begin(), selected.end(), id) != selected.end());
            if (expandable)
            {
                form.Button("fold/" + id, open ? "Collapse" : "Expand", [this, id] {
                    if (!m_collapsed.erase(id)) m_collapsed.insert(id);
                });
                if (open) for (const auto& child : node.children) self(self, *child, depth + 1);
            }
        };
        walk(walk, *root, 0);
    }
    return form.Finish();
}

std::unique_ptr<UIElement> UIDocumentDesigner::BuildLibrary(float width, float height)
{
    RetainedEditorForm form("library", width, height);
    auto search = std::make_unique<UI::TextField>("palette-filter");
    UI::TextFieldOptions options;
    options.placeholder = "Search controls";
    options.commitMode = UI::ETextFieldCommitMode::Continuous;
    search->Synchronize(m_filter, options);
    ApplyPanelSearchField(*search);
    search->AddEventListener(UI::UIEventType::ValueChanged, [this](UI::UIEvent& event)
                             { m_filter = static_cast<const UI::TextField&>(*event.target).GetEditBuffer(); });
    form.Add(std::move(search), GetEditorMetrics().controlHeight);
    const auto normalize = [](std::string_view value)
    {
        std::string key;
        for (const unsigned char ch : value)
            if (std::isalnum(ch))
                key += static_cast<char>(std::tolower(ch));
        return key;
    };
    const auto filter = normalize(m_filter);
    std::map<std::string, std::vector<std::string>> groups;
    for (const auto& type : UIDocumentDesignerModel::GetElementTypes())
    {
        if (!filter.empty() && normalize(type).find(filter) == std::string::npos)
            continue;
        const auto* group = type.ends_with("Field")                           ? "Fields" :
                            type.ends_with("View") || type.ends_with("Panel") ? "Containers" :
                                                                                "Controls";
        groups[group].push_back(type);
    }
    for (const auto& [group, types] : groups)
    {
        const auto key = "library/" + group;
        const bool expanded = !filter.empty() || !m_collapsed.contains(key);
        form.Button(key, (expanded ? "v  " : ">  ") + group + " (" + std::to_string(types.size()) + ")", [this, key]
                    {
            if (!m_collapsed.erase(key))
                m_collapsed.insert(key); },
                    expanded);
        if (!expanded)
            continue;
        for (const auto& type : types)
        {
            auto item = std::make_unique<UI::Button>("add/" + type);
            item->SetText(type);
            item->SetTooltip(type);
            ApplyPanelControl(*item);
            item->AddEventListener(UI::UIEventType::Click, [this, type](UI::UIEvent&)
                                   {
            auto parent = m_model.GetSelectedNodeGuid();
            if (parent.empty())
                parent = m_model.GetRootGuid();
            (void)m_model.AddChild(parent, type); });
            item->AddEventListener(UI::UIEventType::PointerDown, [](UI::UIEvent& event)
                                   { event.requestPointerCapture = true; });
            item->AddEventListener(UI::UIEventType::PointerUp, [this, type](UI::UIEvent& event)
                                   {
            if (!m_preview || !m_preview->GetRoot() || !UI::ContainsPoint(m_viewport, event.position))
                return;
            const auto scale = DocumentScale(m_viewport, m_referenceSize, m_zoom);
            const auto point = (event.position - DocumentOrigin(m_viewport, m_referenceSize, scale, m_pan)) * (1.0f / scale);
            auto* parent = HitElement(*m_preview->GetRoot(), point);
            while (parent && !m_model.FindNode(parent->GetNodeGuid().ToString()))
                parent = parent->GetParent();
            if (!parent)
                return;
            const auto bounds = SurfaceRect(*parent);
            const auto offset = point - Vec2{bounds.x, bounds.y} + parent->GetScrollOffset();
            const auto id = parent->GetNodeGuid().ToString();
            if (parent->GetLayout().mode == UI::UILayoutMode::Absolute)
                (void)m_model.AddChildAt(id, type, offset.x, offset.y);
            else
                (void)m_model.AddChild(id, type); });
            form.Add(std::move(item), GetEditorMetrics().controlHeight);
        }
    }
    if (groups.empty())
        form.Label("no-controls", "No matching controls");
    return form.Finish();
}

std::unique_ptr<UIElement> UIDocumentDesigner::BuildSource(float width, float height)
{
    RetainedEditorForm form("source-view", width, height);
    if (m_cachedSource != m_sourceView)
    {
        m_sourceLines.clear();
        const auto append = [this](const std::string& source)
        {
            std::istringstream stream(source);
            std::string text;
            while (std::getline(stream, text))
                m_sourceLines.push_back(text);
        };
        if (m_sourceView == SourceView::Nxml)
            append(UI::NxmlWriter::Write(m_model.GetDocument()));
        else
        {
            for (const auto& path : m_model.GetDocument().GetStyleSheets())
                m_sourceLines.push_back(path);
            if (m_preview)
                for (const auto& sheet : m_previewDocument.GetStyleSheets())
                    if (sheet)
                        append(UI::NSSWriter::Write(*sheet));
            if (m_sourceLines.empty())
                m_sourceLines.emplace_back("No loaded style sheets");
        }
        m_cachedSource = m_sourceView;
    }
    if (m_sourceView == SourceView::Nss && m_preview && m_model.GetSelectedNode())
    {
        std::set<std::string> names;
        for (const auto& sheet : m_previewDocument.GetStyleSheets())
        {
            if (!sheet)
                continue;
            for (const auto& rule : sheet->GetRules())
            {
                if (!rule.selector.className.empty())
                    names.insert(rule.selector.className);
                names.insert(rule.selector.classNames.begin(), rule.selector.classNames.end());
                for (const auto& part : rule.selector.parts)
                    names.insert(part.classes.begin(), part.classes.end());
            }
        }
        const auto& classes = m_model.GetSelectedNode()->classes;
        for (const auto& name : names)
        {
            const bool applied = std::find(classes.begin(), classes.end(), name) != classes.end();
            form.Button("class/" + name, (applied ? "-  ." : "+  .") + name, [this, name, applied]
                        {
                const auto selected = m_model.GetSelectedNodes();
                m_model.BeginTransaction("Change UI classes");
                for (const auto& id : selected)
                {
                    const auto* node = m_model.FindNode(id);
                    if (!node)
                        continue;
                    std::string next;
                    for (const auto& existing : node->classes)
                    {
                        if (existing == name)
                            continue;
                        if (!next.empty())
                            next += ' ';
                        next += existing;
                    }
                    if (!applied)
                    {
                        if (!next.empty())
                            next += ' ';
                        next += name;
                    }
                    (void)m_model.SetNodeString(id, "className", next);
                }
                m_model.EndTransaction(); },
                        applied);
        }
    }
    for (size_t i = 0; i < m_sourceLines.size(); ++i)
        form.Label("line/" + std::to_string(i + 1), m_sourceLines[i]);
    return form.Finish();
}

std::unique_ptr<UIElement> UIDocumentDesigner::BuildInspector(float width, float height)
{
    const auto id = m_model.GetSelectedNodeGuid();
    RetainedEditorForm form("properties/" + id, width, height);
    const auto* node = m_model.GetSelectedNode();
    if (!node) return form.Finish();
    form.Label("element-type", node->xmlType);
    if (m_renaming)
        form.Label("rename", "Rename Element");
    const auto field = [&](const char* path, const char* label, auto fallback) {
        using T = decltype(fallback);
        const auto stored = m_model.GetNodeProperty(id, path);
        const T value = stored ? std::get<T>(*stored) : fallback;
        constexpr auto kind = std::is_same_v<T, std::string> ? InspectorPropertyKind::String :
            std::is_same_v<T, bool> ? InspectorPropertyKind::Boolean : InspectorPropertyKind::Float;
        form.Field(FormProperty(path, label, kind), meta::Variant(value), [this, id, path](meta::Variant next, uint64_t) {
            if (id != m_model.GetSelectedNodeGuid()) return;
            (void)m_model.SetNodePropertyOnSelection(path, next.GetValue<T>());
            m_renaming = false;
        });
    };
    const auto vector = [&](const char* path, const char* label, Vec2 fallback) {
        auto start = fallback;
        if (const auto value = m_model.GetNodeProperty(id, path))
            start = std::get<Vec2>(*value);
        form.Field(FormProperty(path, label, InspectorPropertyKind::Vector2), meta::Variant(start),
            [this, id, path, start](meta::Variant next, uint64_t mask) {
                if (id != m_model.GetSelectedNodeGuid()) return;
                const auto edited = next.GetValue<Vec2>();
                auto guidList = m_model.GetSelectedNodes();
                m_model.BeginTransaction("Edit UI layout");
                for (const auto& guid : guidList)
                {
                    auto current = start;
                    if (const auto value = m_model.GetNodeProperty(guid, path))
                        current = std::get<Vec2>(*value);
                    if (mask & 1) current.x = edited.x;
                    if (mask & 2) current.y = edited.y;
                    (void)m_model.SetNodeVector2(guid, path, current.x, current.y, false);
                }
                m_model.EndTransaction();
            });
    };
    field("name", "Name", std::string{});
    field("className", "Classes", std::string{});
    field("text", "Text", std::string{});
    const auto* descriptor = UI::NxmlTypeRegistry::Find(node->xmlType);
    auto* instance = m_preview && m_preview->GetRoot() ? m_preview->GetRoot()->FindByGuid(node->nodeGuid) : nullptr;
    if (descriptor && instance && node->templateSource.empty())
    {
        meta::Variant target(instance, descriptor->type, meta::raw_object);
        for (const auto& attribute : descriptor->attributes)
        {
            const auto type = attribute.field.GetType();
            const auto path = "attribute." + attribute.name;
            auto property = FormProperty(path, attribute.name, GetInspectorPropertyKind(type));
            property.valueType = type;
            auto current = attribute.field.GetValue(target);
            if (!current.IsValid() || current.GetType() != type)
                continue;
            form.Field(std::move(property), current, [this, id, path, type](meta::Variant next, uint64_t)
                       {
                if (id == m_model.GetSelectedNodeGuid() && next.IsValid() && next.GetType() == type)
                    (void)m_model.SetNodePropertyOnSelection(path, type.FormatScalar(next)); });
        }
    }
    form.Label("local-styles", "Local Styles");
    field("style.visible", "Visible", true);
    field("style.enabled", "Enabled", true);
    field("style.interactive", "Interactive", false);
    field("style.opacity", "Opacity", 1.0f);
    form.Label("layout-section", "Layout");
    field("layout.spacing", "Spacing", 0.0f);
    vector("layout.size", "Size", {});
    vector("layout.offsetMin", "Offset Min", {});
    vector("layout.offsetMax", "Offset Max", {});
    vector("layout.anchorMin", "Anchor Min", {});
    vector("layout.anchorMax", "Anchor Max", {});
    vector("layout.pivot", "Pivot", {});
    vector("layout.minSize", "Min Size", {});
    vector("layout.maxSize", "Max Size", {});
    vector("layout.margin", "Margin", {});
    vector("layout.padding", "Padding", {});
    field("layout.flexGrow", "Flex Grow", 0.0f);
    field("layout.aspectRatio", "Aspect Ratio", 0.0f);
    field("layout.clipChildren", "Clip Children", false);
    auto modes = FormProperty("layout.mode", "Layout", InspectorPropertyKind::Choice);
    for (const auto* mode : {"Absolute", "Stack", "Flex", "Grid", "Overlay", "Scroll"})
        modes.choices.push_back({mode, mode});
    const auto layoutMode = m_model.GetNodeProperty(id, "layout.mode");
    form.Field(std::move(modes), meta::Variant(layoutMode ? std::get<std::string>(*layoutMode) : std::string("Absolute")),
        [this, id](meta::Variant value, uint64_t) {
            if (id == m_model.GetSelectedNodeGuid()) (void)m_model.SetNodePropertyOnSelection("layout.mode", value.GetValue<std::string>());
        });
    form.Button("forward", "Bring Forward", [this, id] { (void)m_model.BringNodeForward(id); });
    form.Button("backward", "Send Backward", [this, id] { (void)m_model.SendNodeBackward(id); });
    if (!m_model.IsRootNode(id))
    {
        auto parents = FormProperty("parent", "Parent", InspectorPropertyKind::Choice);
        const auto add = [&](auto&& self, const VisualElementAsset& value) -> void {
            if (!value.nodeGuid.IsValid()) return;
            const auto guid = value.nodeGuid.ToString();
            if (guid == id) return;
            parents.choices.push_back({guid, value.name.empty() ? guid : value.name});
            for (const auto& child : value.children) self(self, *child);
        };
        if (const auto* root = m_model.GetDocument().GetRoot()) add(add, *root);
        form.Field(std::move(parents), meta::Variant(m_model.GetNodeParentGuid(id)), [this, id](meta::Variant selected, uint64_t) {
            const auto parent = selected.GetValue<std::string>();
            (void)m_model.MoveNode(id, parent, m_model.GetChildCount(parent));
        });
    }
    return form.Finish();
}

std::unique_ptr<UIElement> UIDocumentDesigner::BuildPreview(Rect viewport)
{
    auto element = std::make_unique<PreviewElement>([this](UI::UiPaintContext& context, Rect rect) {
        if (!m_preview || rect.width <= 0 || rect.height <= 0) return;
        const auto scale = DocumentScale(rect, m_referenceSize, m_zoom);
        const auto origin = DocumentOrigin(rect, m_referenceSize, scale, m_pan);
        m_preview->UpdateLayout(m_referenceSize);
        const auto snapshot = m_preview->BuildDrawSnapshot(context.Snapshot().frameId,
            static_cast<uint32_t>(std::ceil(m_referenceSize.x)), static_cast<uint32_t>(std::ceil(m_referenceSize.y)), 1.0f);
        if (snapshot)
            AppendPreview(context, *snapshot, rect, origin, scale);
        const auto tint = GetEditorMenuCheckmarkColor();
        const std::array<float, 4> color{tint.r, tint.g, tint.b, 1.0f};
        auto& output = context.Snapshot();
        const auto clip = output.AddClip({rect.x, rect.y, rect.x + rect.width, rect.y + rect.height});
        for (const auto& id : m_model.GetSelectedNodes())
        {
            const auto* node = m_model.FindNode(id);
            const auto* selected = node ? m_preview->GetElement(node->nodeGuid) : nullptr;
            if (!selected)
                continue;
            const auto box = SurfaceRect(*selected);
            const float left = origin.x + box.x * scale;
            const float top = origin.y + box.y * scale;
            const float right = left + box.width * scale;
            const float bottom = top + box.height * scale;
            output.AddQuad(left, top, right, top + 1, color, clip);
            output.AddQuad(left, bottom - 1, right, bottom, color, clip);
            output.AddQuad(left, top, left + 1, bottom, color, clip);
            output.AddQuad(right - 1, top, right, bottom, color, clip);
        }
    });
    m_viewport = viewport;
    RetainedEditorForm::Place(*element, viewport);
    ApplyPanelSurface(*element);
    element->SetInteractive(true);
    element->AddEventListener(UI::UIEventType::PointerDown, [this](UI::UIEvent& event) {
        if (!m_preview || !m_preview->GetRoot()) return;
        const auto rect = SurfaceRect(*event.currentTarget);
        const auto scale = DocumentScale(rect, m_referenceSize, m_zoom);
        const auto origin = DocumentOrigin(rect, m_referenceSize, scale, m_pan);
        const auto point = (event.position - origin) * (1.0f / scale);
        const auto* selected = HitElement(*m_preview->GetRoot(), point);
        while (selected && !m_model.FindNode(selected->GetNodeGuid().ToString()))
            selected = selected->GetParent();
        if (!selected) { m_model.ClearSelection(); return; }
        const auto id = selected->GetNodeGuid().ToString();
        if (event.modifiers & UI::UIInputModifierControl) { m_model.ToggleSelection(id); return; }
        if (event.modifiers & UI::UIInputModifierShift) { m_model.AddToSelection(id); return; }
        m_model.SelectNode(id);
        if (!m_model.IsRootNode(id))
        {
            m_dragNode = id;
            m_dragStart = point;
            m_dragApplied = {};
            event.requestPointerCapture = true;
        }
    });
    element->AddEventListener(UI::UIEventType::PointerMove, [this](UI::UIEvent& event) {
        if (m_dragNode.empty()) return;
        const auto rect = SurfaceRect(*event.currentTarget);
        const auto scale = DocumentScale(rect, m_referenceSize, m_zoom);
        const auto delta = (event.position - DocumentOrigin(rect, m_referenceSize, scale, m_pan)) * (1.0f / scale) - m_dragStart;
        if (!m_dragging && std::hypot(delta.x, delta.y) * scale < 4.0f) return;
        if (!m_dragging)
        {
            m_model.BeginTransaction("Move UI Element");
            m_dragging = true;
        }
        const auto step = delta - m_dragApplied;
        if (m_model.NudgeNode(m_dragNode, step.x, step.y)) m_dragApplied = delta;
    });
    element->AddEventListener(UI::UIEventType::PointerUp, [this](UI::UIEvent&) {
        if (m_dragging) m_model.EndTransaction();
        m_dragging = false;
        m_dragNode.clear();
    });
    element->AddEventListener(UI::UIEventType::PointerCancel, [this](UI::UIEvent&) { CancelGesture(); });
    element->AddEventListener(UI::UIEventType::Scroll, [this](UI::UIEvent& event) {
        if (m_dragging) return;
        const auto bounds = SurfaceRect(*event.currentTarget);
        const auto beforeScale = DocumentScale(bounds, m_referenceSize, m_zoom);
        const auto local = (event.position - DocumentOrigin(bounds, m_referenceSize, beforeScale, m_pan)) * (1.0f / beforeScale);
        m_zoom = std::clamp(m_zoom * std::pow(1.15f, -event.wheel), 0.1f, 16.0f);
        const auto afterScale = DocumentScale(bounds, m_referenceSize, m_zoom);
        m_pan = event.position - DocumentOrigin(bounds, m_referenceSize, afterScale, {}) - local * afterScale;
        event.StopPropagation();
    });
    return element;
}

void UIDocumentDesigner::PrepareContent()
{
    PollExternalChanges();
    ObserveContent(m_model.GetDocumentRevision(), m_model.GetSelectedNodes(), m_model.IsLoaded(), m_model.IsDirty());
    ObserveContent(m_externalChange, m_pendingPath, m_status, m_sourceView, m_filter, m_collapsed);
    ObserveContent(m_dragging, m_renaming, m_zoom, m_pan.x, m_pan.y, IsCommandEnabled("undo"), IsCommandEnabled("redo"));
    for (const auto& diagnostic : m_model.GetDiagnostics())
        ObserveContent(diagnostic.path, diagnostic.message);
}

void UIDocumentDesigner::UpdateContent(UI::UIElement& root, float, float)
{
    if (!m_preview || !m_preview->GetRoot())
        return;
    m_preview->RefreshResources();
    const auto& document = *m_preview->GetRoot();
    if (document.IsPaintDirty() || document.IsLayoutDirty() || document.IsStyleDirty() || document.HasActiveStyleTransition() || document.SubtreeHasTimeBasedPaint())
    {
        if (auto* preview = root.FindByName("document-preview"))
            preview->MarkPaintDirty();
    }
}

std::unique_ptr<UIElement> UIDocumentDesigner::BuildContent(float width, float height)
{
    UI::IdentityScopeGuard identity(GetContentIdentity());
    auto root = std::make_unique<UIElement>(UI::UIElementType::Panel, "designer");
    RetainedEditorForm::Place(*root, {0, 0, width, height});
    ApplyPanelSurface(*root);
    const bool loaded = m_model.IsLoaded();
    const auto& metrics = GetEditorMetrics();
    const float barHeight = metrics.toolbarHeight;
    const float gap = metrics.toolbarGap;
    const bool notices = m_externalChange || !m_status.empty() || !m_pendingPath.empty() || !m_model.GetDiagnostics().empty();
    const float noticeHeight = notices ? (std::min)(height * 0.35f, 110.0f) : 0.0f;
    const float headerHeight = barHeight + noticeHeight;
    auto& top = AddPanelToolbar(*root, "designer-toolbar", 0, 0, width, barHeight);
    auto path = std::make_unique<UI::TextField>("document-path");
    UI::TextFieldOptions options;
    options.commitMode = UI::ETextFieldCommitMode::Continuous;
    options.placeholder = "Path to a .nxml document";
    path->Synchronize(m_openPath, options);
    path->AddEventListener(UI::UIEventType::ValueChanged, [this](UI::UIEvent& event)
                           { m_openPath = static_cast<const UI::TextField&>(*event.target).GetEditBuffer(); });
    const float left = (std::min)(260.0f, width * 0.24f);
    const float right = (std::min)(340.0f, width * 0.30f);
    const float center = width - left - right;
    const float slot = (std::min)(68.0f, center / 6.0f);
    const float pathWidth = (std::max)(0.0f, width - (loaded ? 8 : 1) * slot - gap);
    RetainedEditorForm::Place(*path, {gap, gap, pathWidth - gap, barHeight - gap * 2});
    top.AddChild(std::move(path));
    const auto tool = [slot, gap, barHeight](UIElement& bar, float x, std::string id, std::string label, std::function<void()> action, bool selected = false)
    {
        auto button = std::make_unique<UI::Button>(id);
        button->SetText(label);
        button->SetTooltip(label);
        button->SetEnabled(static_cast<bool>(action));
        ApplyPanelControl(*button, selected);
        if (action)
            button->AddEventListener(UI::UIEventType::Click, [action](UI::UIEvent&)
                                     { action(); });
        RetainedEditorForm::Place(*button, {x, gap, slot - gap, barHeight - gap * 2});
        bar.AddChild(std::move(button));
    };
    tool(top, pathWidth, "open", "Open", [this]
         { OpenDocument(m_openPath); });
    const auto command = [this, &tool](UIElement& bar, float x, const char* id, const char* title)
    {
        tool(bar, x, id, title, IsCommandEnabled(id) ? std::function<void()>{[this, id]
                                                                             { (void)ExecuteCommand(id); }} :
                                                       nullptr);
    };
    if (loaded)
    {
        const std::array commands{
            std::pair{"save", "Save"}, std::pair{"revert", "Reload"}, std::pair{"undo", "Undo"}, std::pair{"redo", "Redo"}, std::pair{"duplicate", "Clone"}, std::pair{"delete", "Delete"}, std::pair{"frame-selection", "Focus"}};
        float x = pathWidth;
        for (const auto& [id, title] : commands)
            command(top, x += slot, id, title);
    }
    RetainedEditorForm toolbar("document-notices", width, noticeHeight);
    if (m_externalChange) toolbar.Label("external", "Source changed on disk.");
    if (!m_status.empty()) toolbar.Label("status", m_status);
    if (!m_pendingPath.empty())
    {
        toolbar.Label("pending", "Save or discard changes before opening another revision.");
        if (!m_externalChange) toolbar.Button("pending-save", "Save and Continue", [this] {
            const auto path = m_pendingPath;
            if (SaveDocument()) LoadDocument(path);
        });
        toolbar.Button("pending-discard", "Discard and Continue", [this] { const auto path = m_pendingPath; LoadDocument(path); });
        toolbar.Button("pending-cancel", "Cancel", [this] { m_pendingPath.clear(); });
    }
    for (size_t i = 0; i < m_model.GetDiagnostics().size(); ++i)
    {
        const auto diagnostic = m_model.GetDiagnostics()[i];
        toolbar.Button("diagnostic/" + std::to_string(i), diagnostic.path + "  " + diagnostic.message, [this, diagnostic] {
            if (const auto* node = m_model.FindNodeByDiagnosticPath(diagnostic.path))
                m_model.SelectNode(node->nodeGuid.ToString());
        });
    }
    if (notices)
    {
        auto messages = toolbar.Finish();
        RetainedEditorForm::Place(*messages, {0, barHeight, width, noticeHeight});
        root->AddChild(std::move(messages));
    }
    if (!loaded || height <= headerHeight + barHeight || width <= 0)
        return root;
    UpdatePreview();
    if (m_preview)
        m_preview->RefreshResources();
    const float body = height - headerHeight;
    const float section = metrics.panelHeaderHeight;
    const float split = body * 0.52f;
    const auto pane = [&](std::unique_ptr<UIElement> child, Rect bounds)
    {
        RetainedEditorForm::Place(*child, bounds);
        root->AddChild(std::move(child));
    };
    AddPanelHeader(*root, "library-title", "Library", 0, headerHeight, left);
    pane(BuildLibrary(left, (std::max)(0.0f, split - section)), {0, headerHeight + section, left, split - section});
    AddPanelHeader(*root, "hierarchy-title", "Hierarchy", 0, headerHeight + split, left);
    pane(BuildHierarchy(left, (std::max)(0.0f, body - split - section)), {0, headerHeight + split + section, left, body - split - section});
    AddPanelHeader(*root, "inspector-title", "Inspector", width - right, headerHeight, right);
    pane(BuildInspector(right, body - section), {width - right, headerHeight + section, right, body - section});
    auto& canvas = AddPanelToolbar(*root, "canvas-toolbar", left, headerHeight, center, barHeight);
    command(canvas, 0, "frame-all", "Fit");
    command(canvas, slot, "zoom-out", "-");
    command(canvas, 2 * slot, "zoom-100", "100%");
    command(canvas, 3 * slot, "zoom-in", "+");
    const auto tab = [this, &tool, &canvas](float x, SourceView view, const char* label)
    {
        tool(canvas, x, label, label, [this, view]
             { m_sourceView = m_sourceView == view ? SourceView::Closed : view; },
             m_sourceView == view);
    };
    tab(center - 2 * slot, SourceView::Nxml, "NXML");
    tab(center - slot, SourceView::Nss, "NSS");
    const float sourceHeight = m_sourceView == SourceView::Closed ? 0 : (body - barHeight) * 0.32f;
    root->AddChild(BuildPreview({left, headerHeight + barHeight, center, body - barHeight - sourceHeight}));
    if (sourceHeight > 0)
        pane(BuildSource(center, sourceHeight), {left, height - sourceHeight, center, sourceHeight});
    return root;
}
}
