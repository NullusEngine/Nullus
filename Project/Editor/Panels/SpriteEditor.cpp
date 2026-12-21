#include "SpriteEditor.h"
#include "Panels/EditorPanelPrimitives.h"

#include "Assets/EditorAssetDragPayload.h"
#include "Core/Context.h"
#include "Core/EditorInputFrame.h"
#include "Inspector/AssetImporterEditing.h"
#include "Inspector/InspectorValueField.h"
#include "Sprites/SpriteDocument.h"
#include "Sprites/SpriteEditorValidation.h"
#include "Undo/EditorUndoService.h"
#include <Core/ServiceLocator.h>
#include <Rendering/Resources/Texture2D.h>
#include <Rendering/Resources/Loaders/TextureLoader.h>
#include <Rendering/Context/DriverAccess.h>
#include <UI/Controls/Button.h>
#include <UI/Controls/Image.h>
#include <UI/Controls/Label.h>
#include <UI/Controls/ScrollView.h>
#include <UI/Controls/Shape.h>
#include <UI/Controls/TextField.h>
#include <UI/Core/IdentityScope.h>
#include <UI/Events/UIWindowInput.h>
#include <UI/Rendering/UiDrawDataSnapshot.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <type_traits>

namespace NLS::Editor
{
namespace A = NLS::Core;
namespace
{
EditorUndoService* UndoService()
{
    return NLS::Core::ServiceLocator::Contains<EditorUndoService>() ? &NLS_SERVICE(EditorUndoService) : nullptr;
}

void Place(UI::UIElement& control, float x, float y, float width, float height)
{
    UI::UILayoutParams layout;
    layout.offsetMin = {x, y};
    layout.size = {std::max(0.0f, width), std::max(0.0f, height)};
    layout.clipChildren = true;
    control.SetLayout(layout);
}

Maths::Color Color(unsigned red, unsigned green, unsigned blue, unsigned alpha)
{
    return {red / 255.0f, green / 255.0f, blue / 255.0f, alpha / 255.0f};
}

void Outline(UI::Shape& shape, Maths::Vector2 min, Maths::Vector2 max, Maths::Color color, float width = 1.0f)
{
    shape.AddShapePolyline({min, {max.x, min.y}, max, {min.x, max.y}, min}, width, color);
}

void FillRect(UI::Shape& shape, Maths::Vector2 min, Maths::Vector2 max, Maths::Color color)
{
    shape.AddShapePolygon({min, {max.x, min.y}, max, {min.x, max.y}}, color);
}
}

struct SpriteEditor::State
{
    SpriteDocument document;
#if defined(NLS_ENABLE_TEST_HOOKS)
    SpriteEditorValidation validation;
#endif
    std::unique_ptr<Render::Texture2D> preview;
    std::shared_ptr<Render::RHITextureView> view;
    std::string openPath,selected,error;
    A::SpriteGridSettings grid;
    int tool = 0,threshold = 0,minimumPixels = 1;
    float zoom = 1;
    Maths::Vector2 pan{}, startPixel{};
    UI::UiTextureId previewId{};
    uint64_t lastInputFrame = 0;
    UI::UIWindowInput clickInput;
    bool showGridSettings = false, showAutomaticSettings = false;
    bool dropHover = false;
    Maths::Rect dropZoneRect{};
    bool drawing = false,moving = false,resizing = false;
    bool showMesh = true;
    uint64_t dragRevision = 0;
    uint64_t editSerial = 1;
    std::vector<A::SpriteSliceDefinition> working;
    A::SpriteSliceDefinition original;
    bool movingPoint=false,creatingPath=false,newPathHole=false,showPhysics=true;
    int physicsPath=0,physicsPoint=0;
    A::SpriteOutlineSettings workingPhysics;
    A::SpriteOutlinePoint originalPoint{};
    A::SpriteOutlinePoint pointGrabOffset{};
    std::vector<A::SpriteOutlinePoint> newPath;
    std::string physicsOwner;

    explicit State(std::filesystem::path root):document(std::move(root),UndoService()){}
    void CancelGesture()
    {
        drawing=moving=resizing=false;
        working.clear();
        movingPoint=creatingPath=false;workingPhysics={};newPath.clear();physicsOwner.clear();
    }
    ~State() { ClearPreview(); }

    void ClearPreview()
    {
        if (auto* driver = Render::TryGetLocatedDriver(); driver && previewId.IsValid())
            Render::DriverUIAccess::ReleaseUiTextureView(*driver, view);
        previewId = {};
        view.reset();
        preview.reset();
    }

    void Upload()
    {
        auto* driver = Render::TryGetLocatedDriver();
        if (!driver || document.Pixels().empty()) return;
        if (view)
        {
            if (!previewId.IsValid()) previewId = Render::DriverUIAccess::RegisterUiTextureView(
                *driver, view, UI::UiTextureSynchronizationScope::PreviousFrameOrStatic);
            return;
        }
        preview.reset(NLS::Render::TextureLoader::CreateFromRgba8Memory(
            document.Pixels().data(),document.Pixels().size(),document.Width(),document.Height(),
            Render::ETextureFilteringMode::NEAREST,Render::ETextureFilteringMode::NEAREST,false));
        if (preview)
        {
            view = preview->GetOrCreateExplicitTextureView("SpriteEditorPreview");
            if (view) previewId = Render::DriverUIAccess::RegisterUiTextureView(
                *driver, view, UI::UiTextureSynchronizationScope::PreviousFrameOrStatic);
        }
    }
    void CommitProperty(const SpriteDocumentView& state,const A::SpriteSliceDefinition& value,
        const char* field,bool singleProperties)
    {
        const auto merge="sprite-editor:"+document.Target().assetId+":"+selected+":"+field+":"+std::to_string(editSerial);
        if(!state.multiple&&singleProperties)document.EditSingle(value.pivot,value.pixelsPerUnit,merge,value.border);
        else
        {
            auto changed=state.slices;
            for(auto& slice:changed)if(slice.id==selected){slice=value;break;}
            document.EditSlices(std::move(changed),"Edit Sprite "+std::string(field),merge);
        }
    }
    A::SpriteOutlineSettings EditablePhysics(const SpriteDocumentView& state) const
    {
        A::SpriteOutlineSettings settings;settings.mode=A::SpriteOutlineMode::Custom;
        for(const auto& slice:state.slices)if(slice.id==selected)settings.threshold=slice.physics.threshold;
        if(state.artifacts)for(const auto& sprite:*state.artifacts)if(sprite.id==selected)settings.paths=sprite.physicsPaths;
        return settings;
    }
    bool DeletePhysicsPoint(const SpriteDocumentView& state)
    {
        auto settings=EditablePhysics(state);
        if(physicsPath<0||size_t(physicsPath)>=settings.paths.size())return false;
        auto& points=settings.paths[physicsPath].points;
        if(points.size()<=3||physicsPoint<0||size_t(physicsPoint)>=points.size())return false;
        points.erase(points.begin()+physicsPoint);physicsPoint=std::min(physicsPoint,int(points.size())-1);
        return document.EditPhysics(selected,settings,"Delete Sprite physics point");
    }
    bool FinishPhysicsPath(const SpriteDocumentView& state)
    {
        if(newPath.size()<3){error="A physics path needs at least three points.";return false;}
        auto settings=EditablePhysics(state);settings.paths.push_back({newPath,newPathHole});
        if(!document.EditPhysics(selected,settings,"Create Sprite physics path"))return false;
        physicsPath=int(settings.paths.size())-1;physicsPoint=0;CancelGesture();error.clear();return true;
    }
    void PhysicsCanvas(const SpriteDocumentView& state, UI::Shape& shape, Maths::Vector2 imageOrigin,
        float scale, Maths::Vector2 mouse, Maths::Vector2 pointer, bool hit,
        bool down, bool clicked, bool released, bool doubleClick, bool shift, bool finish, bool remove)
    {
        const auto found=std::find_if(state.slices.begin(),state.slices.end(),[&](const auto& value){return value.id==selected;});
        if(found==state.slices.end()){CancelGesture();return;}
        const auto& slice=*found;
        const auto position=[&](const A::SpriteOutlinePoint& p)
        {return Maths::Vector2{imageOrigin.x+(slice.x+p[0])*scale,imageOrigin.y+(slice.y+p[1])*scale};};
        const A::SpriteOutlinePoint local{std::clamp(mouse.x-slice.x,0.f,float(slice.width)),std::clamp(mouse.y-slice.y,0.f,float(slice.height))};
        const auto editable=EditablePhysics(state);
        if(hit && clicked)
        {
            if(creatingPath&&mouse.x>=slice.x&&mouse.y>=slice.y&&mouse.x<=slice.x+slice.width&&mouse.y<=slice.y+slice.height)
            {
                if(newPath.size()>=3&&std::hypot(local[0]-newPath.front()[0],local[1]-newPath.front()[1])*scale<8)
                    FinishPhysicsPath(state);
                else if(newPath.empty()||std::hypot(local[0]-newPath.back()[0],local[1]-newPath.back()[1])>.0001f)
                {
                    if(newPath.size()<A::MaxSpriteOutlinePoints)newPath.push_back(local);
                    if(doubleClick&&newPath.size()>=3)FinishPhysicsPath(state);
                }
            }
            else if(!creatingPath)
            {
                float nearest=10.f;int pathIndex=-1,pointIndex=-1;
                for(size_t p=0;p<editable.paths.size();++p)for(size_t v=0;v<editable.paths[p].points.size();++v)
                {
                    const auto screen=position(editable.paths[p].points[v]);
                    const auto distance=std::hypot(screen.x-pointer.x,screen.y-pointer.y);
                    if(distance<nearest){nearest=distance;pathIndex=int(p);pointIndex=int(v);}
                }
                if(pathIndex>=0)
                {
                    physicsPath=pathIndex;physicsPoint=pointIndex;workingPhysics=editable;movingPoint=true;
                    originalPoint=workingPhysics.paths[physicsPath].points[physicsPoint];
                    pointGrabOffset={originalPoint[0]-local[0],originalPoint[1]-local[1]};
                    physicsOwner=selected;dragRevision=state.revision;
                }
            }
        }
        if(movingPoint&&down)
        {
            auto& point=workingPhysics.paths[physicsPath].points[physicsPoint];
            point={std::clamp(local[0]+pointGrabOffset[0],0.f,float(slice.width)),std::clamp(local[1]+pointGrabOffset[1],0.f,float(slice.height))};
            if(shift){point[0]=std::round(point[0]);point[1]=std::round(point[1]);}
        }
        if(creatingPath)
        {
            if(remove&&!newPath.empty())newPath.pop_back();
            if(finish)FinishPhysicsPath(state);
        }
        const auto& paths=movingPoint?workingPhysics.paths:editable.paths;
        for(size_t p=0;p<paths.size();++p)
        {
            const auto& path=paths[p];const auto color=path.hole?Color(225,135,255,255):Color(255,170,60,255);
            for(size_t i=0;i<path.points.size();++i)
            {
                const auto a=position(path.points[i]),b=position(path.points[(i+1)%path.points.size()]);shape.AddShapeLine(a, b, 2, color);
                if(tool==2)shape.AddShapeCircle(a, 4, (physicsPath==int(p)&&physicsPoint==int(i))?Color(255,255,255,255):color);
            }
        }
        if(creatingPath)
        {
            const auto color=newPathHole?Color(225,135,255,255):Color(255,170,60,255);
            for(size_t i=0;i<newPath.size();++i)
            {const auto a=position(newPath[i]);shape.AddShapeCircle(a, 4, color);if(i)shape.AddShapeLine(position(newPath[i-1]), a, 2, color);}
            if(!newPath.empty())shape.AddShapeLine(position(newPath.back()), position(local), 1, color);
        }
        if(movingPoint&&released)
        {
            if(workingPhysics.paths[physicsPath].points[physicsPoint]!=originalPoint)
                document.EditPhysics(selected,workingPhysics,"Move Sprite physics point");
            CancelGesture();
        }
    }
    void BuildCanvas(UI::UIElement& region, const SpriteDocumentView& state, Maths::Vector2 origin,
        Maths::Vector2 available, bool focused, bool textInput)
    {
        if((moving||resizing||drawing)&&state.revision!=dragRevision)
        {
            CancelGesture();
            error="Sprite settings changed during the drag. The drag was cancelled.";
        }
        if((movingPoint||creatingPath)&&(state.revision!=dragRevision||physicsOwner!=selected))
        {CancelGesture();error="Sprite settings or selection changed. The physics edit was cancelled.";}
        const auto* context = NLS::Core::ServiceLocator::Contains<Context>() ? &NLS_SERVICE(Context) : nullptr;
        const auto input = context && context->inputManager ? CaptureEditorInputFrame(*context->inputManager)
                                                             : Scripting::GameInputFrame{};
        const auto pointer = input.position - origin;
        const bool newInput = input.sourceInputFrame != lastInputFrame;
        lastInputFrame = input.sourceInputFrame;
        const auto inCanvas = [&](Maths::Vector2 position) {
            return position.x >= 0 && position.y >= 0 && position.x < available.x && position.y < available.y;
        };
        const bool hovered = inCanvas(pointer);
        const bool clicked = newInput && input.mousePressed[0] && focused && input.focused;
        const bool released = newInput && input.mouseReleased[0];
        const auto keyPressed = [&](Windowing::EKey key) {
            return newInput && focused && !textInput && input.pressed[static_cast<size_t>(key)];
        };
        const bool shift = input.keys[static_cast<size_t>(Windowing::EKey::KEY_LEFT_SHIFT)] ||
            input.keys[static_cast<size_t>(Windowing::EKey::KEY_RIGHT_SHIFT)];
        if (!input.focused || !focused)
            clickInput.Reset(input.sourceInputFrame);
        if (!input.focused || !focused || keyPressed(Windowing::EKey::KEY_ESCAPE)) CancelGesture();
        if (!document.Width() || !document.Height() || available.x <= 0 || available.y <= 0) return;
        if (newInput && hovered && input.mouse[2]) pan += input.delta;
        const float fit = std::min(available.x / document.Width(), available.y / document.Height());
        const float scale = fit * zoom;
        const Maths::Vector2 size{document.Width() * scale, document.Height() * scale};
        const Maths::Vector2 imageOrigin{(available.x-size.x)*.5f+pan.x, (available.y-size.y)*.5f+pan.y};
        if (previewId.IsValid())
        {
            auto image = std::make_unique<UI::Image>("sprite-texture");
            UI::ImageOptions options;
            options.textureId = previewId.value;
            options.textureGeneration = previewId.generation;
            options.textureWidth = document.Width();
            options.textureHeight = document.Height();
            (void)image->Synchronize(options);
            Place(*image, imageOrigin.x, imageOrigin.y, size.x, size.y);
            region.AddChild(std::move(image));
        }
        auto overlay = std::make_unique<UI::Shape>("sprite-outlines");
        Place(*overlay, 0, 0, available.x, available.y);
        auto& shape = *overlay;
        uint32_t clickCount = 1u;
        if (clicked && hovered)
        {
            for (auto iterator = input.orderedEvents.rbegin(); iterator != input.orderedEvents.rend(); ++iterator)
            {
                if (iterator->type == Input::InputEventType::ButtonDown && iterator->control == 0u)
                {
                    clickCount = clickInput.CountPointerPress(iterator->timestamp, pointer, 0u);
                    break;
                }
            }
        }
        const bool doubleClick = clickCount >= 2u;
        const auto point=[&](Maths::Vector2 p){return Maths::Vector2{std::clamp((p.x-imageOrigin.x)/scale,0.f,float(document.Width())),
            std::clamp((p.y-imageOrigin.y)/scale,0.f,float(document.Height()))};};
        const auto mouse=point(pointer);
        const bool overImage=pointer.x>=imageOrigin.x&&pointer.y>=imageOrigin.y&&pointer.x<=imageOrigin.x+size.x&&pointer.y<=imageOrigin.y+size.y;
        if(tool!=2&&hovered&&overImage&&clicked)
        {
            startPixel=mouse;working=state.slices;moving=resizing=drawing=false;dragRevision=state.revision;
            if(tool==1)drawing=true;
            else
            {
                for(auto it=state.slices.rbegin();it!=state.slices.rend();++it)
                    if(mouse.x>=it->x&&mouse.y>=it->y&&mouse.x<=it->x+it->width&&mouse.y<=it->y+it->height)
                    {
                        selected=it->id;original=*it;
                        resizing=std::abs((mouse.x-it->x-it->width)*scale)<9&&std::abs((mouse.y-it->y-it->height)*scale)<9;
                        moving=!resizing;break;
                    }
            }
        }
        if((moving||resizing)&&(input.mouse[0] || released))
            for(auto& slice:working)if(slice.id==selected)
            {
                const int dx=int(std::round(mouse.x-startPixel.x)),dy=int(std::round(mouse.y-startPixel.y));
                if(resizing){slice.width=uint32_t(std::clamp(int(original.width)+dx,1,int(document.Width()-slice.x)));
                    slice.height=uint32_t(std::clamp(int(original.height)+dy,1,int(document.Height()-slice.y)));}
                else{slice.x=uint32_t(std::clamp(int(original.x)+dx,0,int(document.Width()-slice.width)));
                    slice.y=uint32_t(std::clamp(int(original.y)+dy,0,int(document.Height()-slice.height)));}
            }
        const auto& visible=(moving||resizing)?working:state.slices;
        for(const auto& slice:visible)
        {
            const Maths::Vector2 a{imageOrigin.x+slice.x*scale,imageOrigin.y+slice.y*scale};
            const Maths::Vector2 b{a.x+slice.width*scale,a.y+slice.height*scale};
            Outline(shape, a, b, slice.id==selected?Color(255,215,64,255):Color(80,180,255,255), slice.id==selected?2.f:1.f);
            if(slice.id==selected){FillRect(shape, {b.x-4,b.y-4}, {b.x+4,b.y+4}, Color(255,215,64,255));
                if(slice.border!=std::array<uint32_t,4>{})
                {
                    const auto color=Color(120,255,140,255);
                    for(const float x:{a.x+slice.border[0]*scale,b.x-slice.border[2]*scale})shape.AddShapeLine({x,a.y}, {x,b.y}, 1, color);
                    for(const float y:{a.y+slice.border[3]*scale,b.y-slice.border[1]*scale})shape.AddShapeLine({a.x,y}, {b.x,y}, 1, color);
                }
                const Maths::Vector2 pivot{a.x+slice.pivot[0]*(b.x-a.x),b.y-slice.pivot[1]*(b.y-a.y)};
                shape.AddShapeRing(pivot, 3, 4, 0, 6.2831853f, Color(255,215,64,255));
                if(!moving&&!resizing&&state.artifacts)for(const auto& sprite:*state.artifacts)if(sprite.id==selected)
                {
                    const auto outline=[&](const A::SpritePixelRect& rect,Maths::Color color)
                    {
                        const Maths::Vector2 start{a.x+rect[0]*scale,a.y+rect[1]*scale};
                        Outline(shape, start, {start.x+rect[2]*scale,start.y+rect[3]*scale},color);
                    };
                    if(sprite.trim)outline(*sprite.trim,Color(255,120,190,255));
                    if(showMesh&&sprite.hasTightMesh)for(const auto& patch:sprite.meshPatches)
                        outline(patch,Color(120,255,220,200));
                }
            }
        }
        if(drawing)
        {
            const Maths::Vector2 a{imageOrigin.x+std::min(startPixel.x,mouse.x)*scale,imageOrigin.y+std::min(startPixel.y,mouse.y)*scale};
            const Maths::Vector2 b{imageOrigin.x+std::max(startPixel.x,mouse.x)*scale,imageOrigin.y+std::max(startPixel.y,mouse.y)*scale};
            Outline(shape, a, b, Color(255,215,64,255), 2);
        }
        if((moving||resizing||drawing)&&released)
        {
            bool changed = false;
            if(drawing)
            {
                A::SpriteSliceDefinition slice;
                // Snap both
                // ends to source pixels, as move/resize do, before comparing.
                // A stationary click inside a source pixel has zero area.
                const auto ax=uint32_t(std::round(startPixel.x)),ay=uint32_t(std::round(startPixel.y));
                const auto bx=uint32_t(std::round(mouse.x)),by=uint32_t(std::round(mouse.y));
                slice.x=std::min(ax,bx);slice.y=std::min(ay,by);
                slice.width=std::max(ax,bx)-slice.x;slice.height=std::max(ay,by)-slice.y;
                if(slice.width&&slice.height)
                {
                    if(!state.multiple&&!working.empty()){const auto rect=slice;slice=working.front();slice.x=rect.x;slice.y=rect.y;slice.width=rect.width;slice.height=rect.height;working.clear();}
                    else{slice.id=Guid::New().ToString();slice.name=document.Path().stem().string()+"_"+std::to_string(working.size());}
                    working.push_back(slice);selected=slice.id;
                    changed = true;
                }
            }
            else for(const auto& slice:working)if(slice.id==selected)
                changed = slice.x!=original.x||slice.y!=original.y||slice.width!=original.width||slice.height!=original.height;
            if(changed)document.EditSlices(working,drawing?"Create Sprite rectangle":resizing?"Resize Sprite rectangle":"Move Sprite rectangle");
            CancelGesture();
        }
        if(tool==2)PhysicsCanvas(state, shape, imageOrigin, scale, mouse, pointer, hovered && overImage, input.mouse[0] || released, clicked, released, doubleClick, shift, keyPressed(Windowing::EKey::KEY_ENTER), keyPressed(Windowing::EKey::KEY_BACKSPACE));
        else if(showPhysics&&state.artifacts)for(const auto& sprite:*state.artifacts)if(sprite.id==selected)
            for(const auto& path:sprite.physicsPaths)for(size_t i=0;i<path.points.size();++i)
            {
                const auto& a=path.points[i];const auto& b=path.points[(i+1)%path.points.size()];
                shape.AddShapeLine({imageOrigin.x+(sprite.x+a[0])*scale,imageOrigin.y+(sprite.y+a[1])*scale},
                    {imageOrigin.x+(sprite.x+b[0])*scale,imageOrigin.y+(sprite.y+b[1])*scale},
                    2, path.hole?Color(225,135,255,255):Color(255,170,60,255));
            }
        region.AddChild(std::move(overlay));
    }
};

SpriteEditor::SpriteEditor(const std::string& title, bool opened, std::filesystem::path root)
    : UI::Panel({.name = title, .identity = "sprite-editor", .dock = UI::EPanelDock::Center, .opened = opened}),
      m(std::make_unique<State>(std::move(root)))
{
}

SpriteEditor::~SpriteEditor() = default;

void SpriteEditor::OnOpenChanged(bool opened)
{
    if (!opened)
        m->CancelGesture();
}

DragVisualMode SpriteEditor::HandleExternalAssetDrag(const EditorAssetDragPayload* payload,
                                                     const Maths::Vector2 localPosition, const bool delivered)
{
    if (payload == nullptr)
    {
        m->dropHover = false;
        return DragVisualMode::None;
    }
    const auto& rect = m->dropZoneRect;
    const bool inside = localPosition.x >= rect.x && localPosition.x < rect.x + rect.width && localPosition.y >= rect.y && localPosition.y < rect.y + rect.height;
    const bool accepts = inside && GetEditorAssetDragPayloadArtifactType(*payload) == NLS::Core::ArtifactType::Texture;
    m->dropHover = accepts;
    if (!delivered || !accepts)
        return accepts ? DragVisualMode::Copy : DragVisualMode::None;
    const auto path = GetEditorAssetDragPayloadPath(*payload);
    m->dropHover = false;
    return !path.empty() && OpenDocument(path) ? DragVisualMode::Copy : DragVisualMode::Rejected;
}

bool SpriteEditor::OpenDocument(const std::filesystem::path& path)
{
    MarkContentDirty();
    if(!m->document.Path().empty())if(const auto current=m->document.Read();current&&(current->dirty||current->reimporting))
    {m->error="Apply or revert the current Sprite changes before opening another texture.";Open();Focus();return false;}
    if(!m->document.Open(path)){m->error=m->document.Error();Open();Focus();return false;}
    m->openPath=m->document.Target().resourcePath;m->selected.clear();m->CancelGesture();m->ClearPreview();
    if(const auto initial=m->document.Read();initial&&!initial->slices.empty())m->selected=initial->slices.front().id;
    m->zoom=1;m->pan={};m->error.clear();Open();Focus();return true;
}
bool SpriteEditor::OwnsShortcuts()const{return IsOpened() && IsFocused();}
bool SpriteEditor::ExecuteCommand(std::string_view command)
{
    MarkContentDirty();
    if(command=="delete"&&m->tool==2)
    {
        if(m->creatingPath){if(!m->newPath.empty())m->newPath.pop_back();return true;}
        m->CancelGesture();const auto state=m->document.Read();return state&&m->DeletePhysicsPoint(*state);
    }
    if(command=="save"||command=="revert"||command=="undo"||command=="redo"||command=="delete"||command=="frame-all")
    m->CancelGesture();
    if(command=="save")return m->document.Apply();
    if(command=="revert")return m->document.Revert();
    if(command=="frame-all"){m->zoom=1;m->pan={};return true;}
    if(command=="cancel"){m->CancelGesture();return true;}
    if(auto* undo=UndoService())
    {
        if(command=="undo")return undo->RequestUndo().Succeeded();
        if(command=="redo")return undo->RequestRedo().Succeeded();
    }
    if(command=="delete")
    {
        auto state=m->document.Read();if(!state||m->selected.empty())return false;
        std::erase_if(state->slices,[&](const auto& slice){return slice.id==m->selected;});
        if(!m->document.EditSlices(std::move(state->slices),"Delete Sprite"))return false;
        m->selected.clear();return true;
    }
    return false;
}

void SpriteEditor::PrepareContent()
{
    ObserveContent(m->dropHover, m->error, m->document.Error());
    if (m->document.Path().empty())
        return;

#if defined(NLS_ENABLE_TEST_HOOKS)
    m->validation.Tick(m->document);
#endif
    if (!m->previewId.IsValid())
        m->Upload();
    const auto importer = ReadImporterEditingState(m->document.Target());
    ObserveContent(importer.available, importer.revision, importer.dirty, importer.reimporting, importer.error);
    ObserveContent(m->document.SourceChanged(), m->previewId.value, m->previewId.generation);
    ObserveContent(m->selected, m->tool, m->showGridSettings, m->showAutomaticSettings, m->showMesh, m->showPhysics);
    ObserveContent(m->zoom, m->pan.x, m->pan.y, m->physicsPath, m->physicsPoint, m->creatingPath, m->newPath.size());
    if (auto* undo = UndoService())
        ObserveContent(undo->CanUndo(), undo->CanRedo());

    if (!IsFocused() || !NLS::Core::ServiceLocator::Contains<Context>())
        return;
    const auto& context = NLS_SERVICE(Context);
    if (!context.inputManager)
        return;
    const auto input = CaptureEditorInputFrame(*context.inputManager);
    const auto pressed = [&](Windowing::EKey key)
    {
        return !WantsTextInput() && input.pressed[static_cast<size_t>(key)];
    };
    ObserveContent(input.focused);
    if (input.sourceInputFrame != m->lastInputFrame && (input.mousePressed[0] || input.mouseReleased[0] || pressed(Windowing::EKey::KEY_ESCAPE) || pressed(Windowing::EKey::KEY_ENTER) || pressed(Windowing::EKey::KEY_BACKSPACE)))
        MarkContentDirty();
    if (m->moving || m->resizing || m->drawing || m->movingPoint || m->creatingPath || input.mouse[2])
        ObserveContent(input.position.x, input.position.y, input.keys[static_cast<size_t>(Windowing::EKey::KEY_LEFT_SHIFT)], input.keys[static_cast<size_t>(Windowing::EKey::KEY_RIGHT_SHIFT)]);
}

std::unique_ptr<UI::UIElement> SpriteEditor::BuildContent(float width, float height)
{
    UI::IdentityScopeGuard identity(GetContentIdentity());
    auto root = std::make_unique<UI::UIElement>(UI::UIElementType::Panel, "sprite-editor");
    Place(*root, 0, 0, width, height);
    ApplyPanelSurface(*root);

    const auto addButton = [](UI::UIElement& parent, std::string id, std::string text,
        Maths::Rect rect, std::function<void()> action, bool selected = false) {
        auto control = std::make_unique<UI::Button>(std::move(id));
        control->SetText(std::move(text));
        control->SetEnabled(static_cast<bool>(action));
        control->SetSelected(selected);
        ApplyPanelControl(*control);
        Place(*control, rect.x, rect.y, rect.width, rect.height);
        if (action) control->AddEventListener(UI::UIEventType::Click,
            [action = std::move(action)](UI::UIEvent&) { action(); });
        parent.AddChild(std::move(control));
    };
    auto path = std::make_unique<UI::TextField>("texture-path");
    UI::TextFieldOptions pathOptions;
    pathOptions.placeholder = "Project texture path";
    pathOptions.commitMode = UI::ETextFieldCommitMode::Continuous;
    path->Synchronize(m->openPath, pathOptions);
    path->AddEventListener(UI::UIEventType::ValueChanged, [this](UI::UIEvent& event) {
        m->openPath = static_cast<const UI::TextField&>(*event.target).GetEditBuffer();
    });
    Place(*path, 4, 4, width - 76, 26);
    root->AddChild(std::move(path));
    addButton(*root, "open", "Open", {width - 66, 4, 62, 26}, [this] { OpenDocument(m->openPath); });
    m->dropZoneRect = {4, 4, width - 76, 26};
    if (m->dropHover)
    {
        auto highlight = std::make_unique<UI::UIElement>(UI::UIElementType::Panel, "texture-path-drop-highlight");
        highlight->SetInteractive(false);
        UI::UIStyle style = highlight->GetStyle();
        style.borderWidth = 1.0f;
        style.borderColor = { 0.36f, 0.62f, 0.96f, 1.0f };
        style.backgroundColor = { 0.28f, 0.52f, 0.86f, 0.14f };
        highlight->SetStyle(style);
        Place(*highlight, m->dropZoneRect.x, m->dropZoneRect.y, m->dropZoneRect.width, m->dropZoneRect.height);
        root->AddChild(std::move(highlight));
    }
    if (m->document.Path().empty()) return root;

    const auto state = m->document.Read();
    const float sidebar = std::min(340.0f, width * 0.42f);
    auto tools = std::make_unique<UI::ScrollView>("sprite-tools/" + m->document.Path().generic_string());
    UI::ScrollViewOptions scroll;
    scroll.region.size = {sidebar, std::max(1.0f, height - 36)};
    scroll.region.offset = {0, 36};
    scroll.region.border = false;
    tools->Synchronize(scroll);
    float y = 4;
    auto label = [&](std::string id, std::string text) {
        auto control = std::make_unique<UI::Label>(std::move(id));
        control->SetText(std::move(text));
        Place(*control, 4, y, sidebar - 8, 25);
        tools->AddChild(std::move(control));
        y += 29;
    };
    auto button = [&](std::string id, std::string text, std::function<void()> action, bool selected = false) {
        addButton(*tools, std::move(id), std::move(text), {4, y, sidebar - 8, 25}, std::move(action), selected);
        y += 29;
    };
    const auto field = [&]<class T>(const std::string& id, const char* name, T value, std::function<void(T)> change,
        std::optional<float> minimum = {}, std::optional<float> maximum = {}, std::initializer_list<const char*> choices = {}) {
        PropertyNode property;
        property.path = PropertyPath(id);
        property.metadata.min = minimum;
        property.metadata.max = maximum;
        if constexpr (std::is_same_v<T, std::string>) property.kind = InspectorPropertyKind::String;
        else if constexpr (std::is_same_v<T, bool>) property.kind = InspectorPropertyKind::Boolean;
        else if constexpr (std::is_same_v<T, float>) property.kind = InspectorPropertyKind::Float;
        else if constexpr (std::is_same_v<T, Maths::Vector2>) property.kind = InspectorPropertyKind::Vector2;
        else if constexpr (std::is_unsigned_v<T>) property.kind = InspectorPropertyKind::UnsignedInteger32;
        else property.kind = InspectorPropertyKind::SignedInteger32;
        if (choices.size())
        {
            property.kind = InspectorPropertyKind::Choice;
            int32_t index = 0;
            for (const auto* choice : choices)
                property.choices.push_back({{}, choice, {}, true, meta::Variant(index++)});
        }
        auto title = std::make_unique<UI::Label>("label/" + id);
        title->SetText(name);
        Place(*title, 4, y, sidebar * 0.48f, 24);
        tools->AddChild(std::move(title));
        PropertyValueCommit commit;
        if (change) commit = [change = std::move(change)](meta::Variant next, uint64_t) { change(next.GetValue<T>()); };
        auto control = BuildInspectorValueField(property, meta::Variant(value), false, std::move(commit));
        Place(*control, sidebar * 0.50f, y, sidebar * 0.50f - 4, 24);
        tools->AddChild(std::move(control));
        y += 28;
    };
    if (!m->document.Error().empty()) label("document-error", m->document.Error());
    if (!m->error.empty()) label("gesture-error", m->error);
    if (!state)
    {
        button("revert-importer", "Revert Importer Changes", [this] { m->document.Revert(); });
        tools->SetContentExtent({sidebar, y});
        root->AddChild(std::move(tools));
        return root;
    }

    const bool editable = !state->reimporting;
    const auto command = [&](const char* id, bool enabled = true) -> std::function<void()> {
        if (!editable || !enabled) return {};
        return [this, id] { ExecuteCommand(id); };
    };
    button("apply", "Apply & Reimport", command("save", state->dirty));
    button("revert", "Revert", command("revert"));
    button("reload", "Reload Source", editable && !state->dirty ? std::function<void()>{[this] {
        const auto source = m->document.Path();
        if (ExecuteCommand("revert")) OpenDocument(source);
    }} : nullptr);
    if (auto* undo = UndoService())
    {
        button("undo", "Undo", command("undo", undo->CanUndo()));
        button("redo", "Redo", command("redo", undo->CanRedo()));
    }
    button("frame", "Frame All", command("frame-all"));
    if (m->document.SourceChanged()) label("source-changed", "Source image changed. Reload before applying changes.");
    label("texture-size", std::to_string(m->document.Width()) + " × " + std::to_string(m->document.Height()) +
        " | " + std::to_string(state->slices.size()) + (state->reimporting ? " sprites | Importing" : " sprites"));
    constexpr std::array toolNames{"Select / Move", "Create", "Physics Points"};
    for (int i = 0; i < static_cast<int>(toolNames.size()); ++i)
        button("tool/" + std::to_string(i), toolNames[i], [this, i] { m->CancelGesture(); m->tool = i; }, m->tool == i);
    button("grid", "Grid Slice", [this] { m->showGridSettings = !m->showGridSettings; }, m->showGridSettings);
    if (m->showGridSettings)
    {
        const auto gridValue = [&](const char* title, uint32_t A::SpriteGridSettings::* member, float minimum) {
            field.template operator()<uint32_t>(title, title, m->grid.*member,
                [this, member](uint32_t value) { m->grid.*member = value; }, minimum, 65535);
        };
        gridValue("Cell Width", &A::SpriteGridSettings::cellWidth, 1);
        gridValue("Cell Height", &A::SpriteGridSettings::cellHeight, 1);
        gridValue("Offset X", &A::SpriteGridSettings::offsetX, 0);
        gridValue("Offset Y", &A::SpriteGridSettings::offsetY, 0);
        gridValue("Padding X", &A::SpriteGridSettings::paddingX, 0);
        gridValue("Padding Y", &A::SpriteGridSettings::paddingY, 0);
        field.template operator()<bool>("partial", "Partial cells", m->grid.includePartialCells,
            [this](bool value) { m->grid.includePartialCells = value; });
        field.template operator()<std::string>("name-prefix", "Name prefix", m->grid.namePrefix,
            [this](std::string value) { m->grid.namePrefix = std::move(value); });
        button("generate-grid", "Generate Grid", editable ? std::function<void()>{[this] {
            m->CancelGesture();
            if (m->document.Grid(m->grid)) m->showGridSettings = false;
        }} : nullptr);
    }
    button("auto", "Auto Slice", [this] { m->showAutomaticSettings = !m->showAutomaticSettings; }, m->showAutomaticSettings);
    if (m->showAutomaticSettings)
    {
        field.template operator()<int32_t>("auto-threshold", "Alpha threshold", m->threshold,
            [this](int32_t value) { m->threshold = value; }, 0, 254);
        field.template operator()<int32_t>("min-pixels", "Minimum pixels", m->minimumPixels,
            [this](int32_t value) { m->minimumPixels = value; }, 1);
        button("generate-auto", "Generate Slices", editable ? std::function<void()>{[this] {
            m->CancelGesture();
            if (m->document.Automatic(uint8_t(m->threshold), uint32_t(m->minimumPixels))) m->showAutomaticSettings = false;
        }} : nullptr);
    }
    for (const auto& slice : state->slices)
        button("slice/" + slice.id, slice.name, [this, id = slice.id] {
            m->CancelGesture(); m->selected = id;
        }, slice.id == m->selected);

    const auto found = std::find_if(state->slices.begin(), state->slices.end(), [&](const auto& value) { return value.id == m->selected; });
    if (found != state->slices.end())
    {
        const auto editSlice = [this, id = found->id](const char* propertyName, bool single, auto change) {
            return [this, id, propertyName, single, change = std::move(change)](auto value) {
                const auto current = m->document.Read();
                if (!current || current->reimporting || m->selected != id) return;
                const auto match = std::find_if(current->slices.begin(), current->slices.end(), [&](const auto& slice) { return slice.id == id; });
                if (match == current->slices.end()) return;
                auto changed = *match;
                change(changed, std::move(value));
                ++m->editSerial;
                m->CommitProperty(*current, changed, propertyName, single);
            };
        };
        const auto key = found->id + '/';
        using Slice = A::SpriteSliceDefinition;
        if (state->multiple)
            field.template operator()<std::string>(key + "name", "Name", found->name, editSlice("name", false,
                [](Slice& slice, std::string value) { slice.name = std::move(value); }));
        const auto rectangle = [&](const char* name, uint32_t Slice::* member, uint32_t limit, float minimum) {
            field.template operator()<uint32_t>(key + name, name, (*found).*member, editSlice(name, false,
                [member](Slice& slice, uint32_t value) { slice.*member = value; }), minimum, static_cast<float>(limit));
        };
        rectangle("X", &Slice::x, m->document.Width() - found->width, 0);
        rectangle("Y", &Slice::y, m->document.Height() - found->height, 0);
        rectangle("Width", &Slice::width, m->document.Width() - found->x, 1);
        rectangle("Height", &Slice::height, m->document.Height() - found->y, 1);
        field.template operator()<Maths::Vector2>(key + "pivot", "Pivot", {found->pivot[0], found->pivot[1]},
            editSlice("pivot", true, [](Slice& slice, Maths::Vector2 value) { slice.pivot = {value.x, value.y}; }), 0, 1);
        field.template operator()<float>(key + "ppu", "Pixels per unit", found->pixelsPerUnit,
            editSlice("pixels per unit", true, [](Slice& slice, float value) { slice.pixelsPerUnit = value; }), 0.0001f, 1000000);
        constexpr std::array borderNames{"Left", "Bottom", "Right", "Top"};
        for (size_t i = 0; i < borderNames.size(); ++i)
            field.template operator()<uint32_t>(key + "border/" + borderNames[i], borderNames[i], found->border[i],
                editSlice(borderNames[i], true, [i](Slice& slice, uint32_t value) { slice.border[i] = value; }));
        const auto editAlpha = [this, id = found->id](auto alpha, auto change) {
            return [this, id, alpha, change](auto value) mutable {
                if (id != m->selected) return;
                change(alpha, value);
                m->document.EditAlpha(id, alpha, "sprite-alpha/" + id + "/" + std::to_string(++m->editSerial));
            };
        };
        field.template operator()<bool>(key + "trim", "Trim transparent", found->alpha.trim,
            editAlpha(found->alpha, [](auto& alpha, bool value) { alpha.trim = value; }));
        field.template operator()<bool>(key + "tight", "Tight mesh", found->alpha.tight,
            editAlpha(found->alpha, [](auto& alpha, bool value) { alpha.tight = value; }));
        field.template operator()<int32_t>(key + "alpha", "Alpha threshold", found->alpha.threshold,
            editAlpha(found->alpha, [](auto& alpha, int32_t value) { alpha.threshold = uint8_t(value); }), 0, 255);
        field.template operator()<bool>(key + "show-mesh", "Show mesh", m->showMesh, [this](bool value) { m->showMesh = value; });
        field.template operator()<bool>(key + "show-physics", "Show physics outline", m->showPhysics,
            [this](bool value) { m->showPhysics = value; });
        field.template operator()<int32_t>(key + "physics-mode", "Physics outline", int32_t(found->physics.mode),
            [this, id = found->id, settings = found->physics](int32_t mode) mutable {
                const auto current = m->document.Read();
                if (!current || m->selected != id) return;
                m->CancelGesture();
                settings.mode = static_cast<A::SpriteOutlineMode>(mode);
                if (settings.mode == A::SpriteOutlineMode::Custom) settings = m->EditablePhysics(*current);
                else settings.paths.clear();
                m->document.EditPhysics(id, settings, "Change Sprite physics mode");
            }, {}, {}, {"None", "From Alpha", "Custom"});
        if (found->physics.mode == A::SpriteOutlineMode::Alpha)
            field.template operator()<int32_t>(key + "physics-threshold", "Physics alpha threshold", found->physics.threshold,
                [this, id = found->id, settings = found->physics](int32_t value) mutable {
                    settings.threshold = uint8_t(value);
                    m->document.EditPhysics(id, settings, "Edit physics alpha threshold");
                }, 0, 255);
        const auto createPath = [this, revision = state->revision](bool hole) {
            m->CancelGesture();
            m->tool = 2;
            m->creatingPath = true;
            m->newPathHole = hole;
            m->physicsOwner = m->selected;
            m->dragRevision = revision;
            m->showPhysics = true;
        };
        button("create-outer", "Create Outer Outline", [createPath] { createPath(false); });
        button("create-hole", "Create Hole", [createPath] { createPath(true); });
        if (m->creatingPath)
            button("finish-path", "Finish Outline", [this] { if (const auto current = m->document.Read()) m->FinishPhysicsPath(*current); });
        const auto editablePhysics = m->EditablePhysics(*state);
        if (!editablePhysics.paths.empty())
        {
            field.template operator()<int32_t>(key + "path", "Outline index", m->physicsPath, [this](int32_t value) {
                m->physicsPath = value;
                m->physicsPoint = 0;
            }, 0, static_cast<float>(editablePhysics.paths.size() - 1));
            const auto pathIndex = std::clamp(m->physicsPath, 0, static_cast<int>(editablePhysics.paths.size()) - 1);
            const auto& points = editablePhysics.paths[pathIndex].points;
            if (!points.empty())
            {
                field.template operator()<int32_t>(key + "point", "Point index", m->physicsPoint,
                    [this](int32_t value) { m->physicsPoint = value; }, 0, static_cast<float>(points.size() - 1));
                const auto pointIndex = std::clamp(m->physicsPoint, 0, static_cast<int>(points.size()) - 1);
                const auto& point = points[pointIndex];
                auto applyPoint = [this, id = found->id, physics = editablePhysics, pathIndex, pointIndex](Maths::Vector2 value) mutable {
                    physics.paths[pathIndex].points[pointIndex] = {value.x, value.y};
                    m->document.EditPhysics(id, physics, "Move Sprite physics point");
                };
                field.template operator()<Maths::Vector2>(key + "point-position", "Point position", {point[0], point[1]},
                    std::move(applyPoint), 0, static_cast<float>(std::max(found->width, found->height)));
                button("insert-point", "Insert Point", [this, id = found->id, physics = editablePhysics, pathIndex, pointIndex]() mutable {
                    auto& vertices = physics.paths[pathIndex].points;
                    const auto a = vertices[pointIndex];
                    const auto b = vertices[(pointIndex + 1) % vertices.size()];
                    vertices.insert(vertices.begin() + pointIndex + 1, {(a[0] + b[0]) * 0.5f, (a[1] + b[1]) * 0.5f});
                    if (m->document.EditPhysics(id, physics, "Insert Sprite physics point")) m->physicsPoint = pointIndex + 1;
                });
                button("delete-point", "Delete Point", points.size() > 3 ? std::function<void()>{[this] {
                    if (const auto current = m->document.Read()) m->DeletePhysicsPoint(*current);
                }} : nullptr);
            }
            button("delete-path", "Delete Outline", [this, id = found->id, physics = editablePhysics, pathIndex]() mutable {
                physics.paths.erase(physics.paths.begin() + pathIndex);
                if (m->document.EditPhysics(id, physics, "Delete Sprite physics path")) m->physicsPath = m->physicsPoint = 0;
            });
        }
        button("delete", "Delete Sprite", command("delete"));
    }
    tools->SetContentExtent({sidebar, y});
    root->AddChild(std::move(tools));

    auto canvas = std::make_unique<UI::UIElement>(UI::UIElementType::Panel, "sprite-canvas");
    const Maths::Vector2 size{width - sidebar, height - 36};
    Place(*canvas, sidebar, 36, size.x, size.y);
    canvas->SetInteractive(true);
    canvas->SetBackgroundColor({0.10f, 0.10f, 0.11f, 1.0f});
    canvas->AddEventListener(UI::UIEventType::Scroll, [this](UI::UIEvent& event) {
        const float previous = m->zoom;
        m->zoom = std::clamp(previous * std::pow(1.15f, -event.wheel), 0.1f, 32.0f);
        m->pan *= m->zoom / previous;
        event.StopPropagation();
    });
    // The panel owns the most recent window-local layout, while the input frame reports screen coordinates.
    Maths::Vector2 origin{GetRect().x + sidebar, GetRect().y + 36};
    if (NLS::Core::ServiceLocator::Contains<Context>())
        if (const auto& window = NLS_SERVICE(Context).window) origin += window->GetPosition();
    m->BuildCanvas(*canvas, *state, origin, size, IsFocused() && editable, WantsTextInput());
    root->AddChild(std::move(canvas));
    return root;
}
}
