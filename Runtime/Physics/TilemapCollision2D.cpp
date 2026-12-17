#include "TilemapCollision2D.h"
#include "Geometry2DInternal.h"
#include <algorithm>
#include <atomic>
#include <cmath>
#include <map>
#include <mutex>
#include <set>
#include <stdexcept>
#include <tuple>

namespace NLS::Physics
{
class TilemapCollisionInput2D
{
public:
    uint64_t identity=0,generation=0;
    TilemapCollisionSettings2D settings;
    std::vector<TileCollisionChunk2D> chunks;
};
class PreparedTilemapCollision2D
{
public:
    uint64_t identity=0,generation=0;
    std::vector<PhysicsShapeDescription2D> shapes;
    std::vector<OneWaySurface2D> oneWays;
};
namespace
{
std::atomic<uint64_t> nextIdentity{1};
constexpr size_t MaximumChunks=64,MaximumTrackedChunks=4096,MaximumCells=4096;
using Point=Maths::Vector2;
bool ValidTransform(const CollisionTransform2D& transform)
{
    const auto x=transform.axisX,y=transform.axisY;
    const double determinant=double(x.x)*y.y-double(x.y)*y.x;
    return ValidGeometryPoint2D(transform.position) && ValidGeometryPoint2D(x) && ValidGeometryPoint2D(y) &&
        std::abs(determinant)>=1e-8 && std::hypot(x.x,x.y)<=1e4 && std::hypot(y.x,y.y)<=1e4;
}
Point Transform(Point p,const CollisionTransform2D& t) { return t.position+t.axisX*p.x+t.axisY*p.y; }
using GroupKey=std::tuple<std::array<uint8_t,16>,uint64_t,float,float,uint32_t,uint32_t,bool,bool,float,float>;
GroupKey Key(const TileCollisionProperties2D& p,Point normal)
{ return {p.material.GetBytes(),p.materialRevision,p.friction,p.restitution,p.layers,p.collisionMask,p.trigger,p.oneWay,normal.x,normal.y}; }
}
struct TilemapCollision2D::State
{
    mutable std::mutex mutex;
    std::weak_ptr<PhysicsWorld2D> world;
    TilemapCollisionSettings2D settings;
    uint64_t identity=nextIdentity.fetch_add(1),generation=1,publishedGeneration=0;
    struct Entry { uint64_t revision=0; std::shared_ptr<const TileCollisionChunk2D> chunk; };
    std::map<std::pair<int32_t,int32_t>,Entry> chunks;
    BodyHandle2D body;
    std::vector<ShapeHandle2D> shapes;
};
TilemapCollision2D::TilemapCollision2D(std::unique_ptr<State> state):m_state(std::move(state)) {}
TilemapCollision2D::~TilemapCollision2D() { Release(); }
std::unique_ptr<TilemapCollision2D> TilemapCollision2D::Create(const std::shared_ptr<PhysicsWorld2D>& world,
    const TilemapCollisionSettings2D& settings,std::string& error)
{
    if(!world || !settings.source.IsValid() || !settings.chunkWidth || settings.chunkWidth>64 || !settings.chunkHeight || settings.chunkHeight>64 ||
        !ValidGeometryPoint2D(settings.cellSize) || settings.cellSize.x<MinEdgeLength2D || settings.cellSize.y<MinEdgeLength2D || !ValidTransform(settings.transform))
    { error="Tilemap collision requires a live world, source GUID, 1..64 chunk dimensions and finite meter geometry."; return {}; }
    auto state=std::make_unique<State>(); state->world=world; state->settings=settings;
    error.clear(); return std::unique_ptr<TilemapCollision2D>(new TilemapCollision2D(std::move(state)));
}
TilemapUpdateStatus2D TilemapCollision2D::QueueChunk(TileCollisionChunk2D chunk,std::string& error)
{
    auto& state=*m_state; std::lock_guard lock(state.mutex);
    if(!chunk.revision || chunk.cells.size()>MaximumCells)
    { error="Tilemap chunk requires a positive revision and at most 4096 cells."; return TilemapUpdateStatus2D::Invalid; }
    const auto key=std::make_pair(chunk.x,chunk.y); const auto previous=state.chunks.find(key);
    if(previous!=state.chunks.end() && chunk.revision<=previous->second.revision) { error.clear(); return TilemapUpdateStatus2D::Stale; }
    if(previous==state.chunks.end() && state.chunks.size()>=MaximumTrackedChunks)
    { error="Tilemap source exceeds its tracked revision limit."; return TilemapUpdateStatus2D::Invalid; }
    size_t live=0,cells=chunk.cells.size();
    for(const auto& [coordinate,entry]:state.chunks) if(entry.chunk && coordinate!=key) { ++live; cells+=entry.chunk->cells.size(); }
    if(live>=MaximumChunks || cells>MaximumCells) { error="Tilemap source exceeds 64 loaded chunks or 4096 cells."; return TilemapUpdateStatus2D::Invalid; }
    size_t vertices=0; std::set<std::pair<uint32_t,uint32_t>> occupied;
    for(const auto& cell:chunk.cells)
    {
        if(cell.x>=state.settings.chunkWidth || cell.y>=state.settings.chunkHeight || !occupied.emplace(cell.x,cell.y).second)
        { error="Tilemap has an out-of-chunk or duplicate cell coordinate."; return TilemapUpdateStatus2D::Invalid; }
        if(!ValidTransform(cell.transform)) { error="Tilemap cell transform is invalid."; return TilemapUpdateStatus2D::Invalid; }
        const auto& p=cell.properties;
        if(p.trigger && p.oneWay) { error="A Tilemap one-way surface cannot also be a Trigger."; return TilemapUpdateStatus2D::Invalid; }
        if(!std::isfinite(p.friction) || p.friction<0 || p.friction>1e4f || !std::isfinite(p.restitution) || p.restitution<0 || p.restitution>1)
        { error="Tilemap cell physics coefficients are invalid."; return TilemapUpdateStatus2D::Invalid; }
        for(const auto& polygon:cell.polygons) { vertices+=polygon.outer.size(); for(const auto& hole:polygon.holes) vertices+=hole.size(); }
        if(vertices>MaxCompositeInputVertices2D) { error="Tilemap chunk contour count exceeds its input budget."; return TilemapUpdateStatus2D::Invalid; }
    }
    auto snapshot=std::make_shared<const TileCollisionChunk2D>(std::move(chunk));
    state.chunks[key]={snapshot->revision,std::move(snapshot)}; ++state.generation; error.clear(); return TilemapUpdateStatus2D::Queued;
}
TilemapUpdateStatus2D TilemapCollision2D::QueueRemoval(int32_t x,int32_t y,uint64_t revision,std::string& error)
{
    auto& state=*m_state; std::lock_guard lock(state.mutex); const auto key=std::make_pair(x,y); const auto previous=state.chunks.find(key);
    if(!revision) { error="Tilemap deletion requires a positive revision."; return TilemapUpdateStatus2D::Invalid; }
    if(previous!=state.chunks.end() && revision<=previous->second.revision) { error.clear(); return TilemapUpdateStatus2D::Stale; }
    if(previous==state.chunks.end() && state.chunks.size()>=MaximumTrackedChunks)
    { error="Tilemap source exceeds its tracked revision limit."; return TilemapUpdateStatus2D::Invalid; }
    state.chunks[key]={revision,{}}; ++state.generation; error.clear(); return TilemapUpdateStatus2D::Queued;
}
std::shared_ptr<const TilemapCollisionInput2D> TilemapCollision2D::Capture() const
{
    const auto& state=*m_state; std::lock_guard lock(state.mutex); auto input=std::make_shared<TilemapCollisionInput2D>();
    input->identity=state.identity; input->generation=state.generation; input->settings=state.settings;
    for(const auto& [_,entry]:state.chunks) if(entry.chunk) input->chunks.push_back(*entry.chunk);
    return input;
}
std::shared_ptr<const PreparedTilemapCollision2D> TilemapCollision2D::Build(const std::shared_ptr<const TilemapCollisionInput2D>& input,std::string& error)
{
    if(!input) { error="Missing immutable Tilemap collision input."; return {}; }
    struct Group { TileCollisionProperties2D properties; Point normal{0,1}; std::vector<CompositePolygon2D> polygons; };
    std::map<GroupKey,Group> groups; size_t totalVertices=0;
    for(const auto& chunk:input->chunks) for(const auto& cell:chunk.cells)
    {
        Point normal{0,1};
        if(cell.properties.oneWay)
        {
            const auto x=input->settings.transform.axisX*cell.transform.axisX.x+input->settings.transform.axisY*cell.transform.axisX.y;
            const auto y=input->settings.transform.axisX*cell.transform.axisY.x+input->settings.transform.axisY*cell.transform.axisY.y;
            const float determinant=x.x*y.y-x.y*y.x;
            normal={-x.y/determinant,x.x/determinant}; const float length=std::hypot(normal.x,normal.y); normal=normal/length;
        }
        const auto worldPoint=[&](Point p)
        {
            const auto local=Transform(p,cell.transform);
            const double gx=(int64_t(chunk.x)*input->settings.chunkWidth+cell.x)*double(input->settings.cellSize.x)+local.x;
            const double gy=(int64_t(chunk.y)*input->settings.chunkHeight+cell.y)*double(input->settings.cellSize.y)+local.y;
            return Transform({float(gx),float(gy)},input->settings.transform);
        };
        auto polygons=cell.polygons;
        if(polygons.empty()) polygons.push_back({{{0,0},{input->settings.cellSize.x,0},input->settings.cellSize,{0,input->settings.cellSize.y}}, {}});
        auto& group=groups[Key(cell.properties,normal)]; group.properties=cell.properties; group.normal=normal;
        for(auto& polygon:polygons)
        {
            for(auto& p:polygon.outer) p=worldPoint(p);
            totalVertices+=polygon.outer.size();
            for(auto& hole:polygon.holes) { totalVertices+=hole.size(); for(auto& p:hole) p=worldPoint(p); }
            if(totalVertices>MaxCompositeInputVertices2D) { error="Loaded Tilemap collision exceeds 16384 contour vertices."; return {}; }
            group.polygons.push_back(std::move(polygon));
        }
    }
    auto prepared=std::make_shared<PreparedTilemapCollision2D>(); prepared->identity=input->identity; prepared->generation=input->generation;
    for(const auto& [_,group]:groups)
    {
        ShapeSettings2D settings; const auto& p=group.properties; settings.density=0; settings.owner=input->settings.owner;
        settings.friction=p.friction; settings.restitution=p.restitution; settings.layers=p.layers; settings.collisionMask=p.collisionMask; settings.trigger=p.trigger;
        std::vector<PhysicsShapeDescription2D> shapes;
        if(!BuildComposite2D(group.polygons,settings,shapes,error,MaxCompositeOutputShapes2D)) return {};
        if(prepared->shapes.size()+shapes.size()>MaxCompositeOutputShapes2D) { error="Tilemap collision exceeds 4096 native shapes."; return {}; }
        for(auto& shape:shapes)
        {
            shape.settings.subShapeId=uint32_t(prepared->shapes.size()+1); prepared->shapes.push_back(std::move(shape));
            OneWaySurface2D surface; surface.enabled=p.oneWay; surface.normal=group.normal; prepared->oneWays.push_back(surface);
        }
    }
    error.clear(); return prepared;
}
TilemapPublishStatus2D TilemapCollision2D::Publish(const std::shared_ptr<const PreparedTilemapCollision2D>& prepared,std::string& error)
{
    auto& state=*m_state; std::lock_guard lock(state.mutex);
    if(!prepared || prepared->identity!=state.identity) { error="Tilemap result belongs to a different source instance."; return TilemapPublishStatus2D::Invalid; }
    if(prepared->generation!=state.generation) { error.clear(); return TilemapPublishStatus2D::Stale; }
    auto world=state.world.lock(); if(!world) { error="Tilemap physics world has expired."; return TilemapPublishStatus2D::WorldExpired; }
    const auto mutation=world->BeginMutationBatch();
    const bool hasBody=world->IsValid(state.body);
    if(hasBody && prepared->generation==state.publishedGeneration && std::all_of(state.shapes.begin(),state.shapes.end(),[&](auto shape){return world->GetShapeBody(shape)==state.body;}))
    { error.clear(); return TilemapPublishStatus2D::Unchanged; }
    if(prepared->shapes.empty())
    {
        if(hasBody) world->Remove(state.body); state.body={}; state.shapes.clear(); state.publishedGeneration=prepared->generation;
        error.clear(); return TilemapPublishStatus2D::Applied;
    }
    std::vector<ShapeHandle2D> attached; attached.reserve(prepared->shapes.size());
    const auto body=hasBody?state.body:world->CreateBody();
    if(!body.IsValid()) { error="Cannot create Tilemap static body."; return TilemapPublishStatus2D::Invalid; }
    try
    {
        for(size_t begin=0;begin<prepared->shapes.size();begin+=MaxCompoundShapes2D)
        {
            const auto end=(std::min)(begin+MaxCompoundShapes2D,prepared->shapes.size());
            std::vector<PhysicsShapeDescription2D> group(prepared->shapes.begin()+begin,prepared->shapes.begin()+end);
            PhysicsCommandBuffer commands(world); const auto ticket=commands.ReplaceShapes2D(body,{},std::move(group)); commands.Commit();
            auto result=commands.GetResult(ticket);
            if(result.status!=PhysicsCommandStatus::Applied) throw std::runtime_error("Tilemap native shape group was rejected.");
            attached.insert(attached.end(),result.shapes2D.begin(),result.shapes2D.end());
            for(size_t i=begin;i<end;++i)
                if(!world->SetOneWaySurface(attached[i],prepared->oneWays[i],error)) throw std::runtime_error(error);
        }
    }
    catch(const std::exception& exception)
    {
        for(auto shape:attached) world->Remove(shape); if(!hasBody) world->Remove(body);
        error=exception.what(); return TilemapPublishStatus2D::Invalid;
    }
    for(auto shape:state.shapes) if(world->GetShapeBody(shape)==state.body) world->Remove(shape);
    state.body=body; state.shapes=std::move(attached); state.publishedGeneration=prepared->generation; error.clear(); return TilemapPublishStatus2D::Applied;
}
void TilemapCollision2D::Release()
{
    auto& state=*m_state; std::lock_guard lock(state.mutex);
    if(auto world=state.world.lock(); world && state.body.IsValid()) world->Remove(state.body);
    state.body={}; state.shapes.clear(); state.publishedGeneration=0; ++state.generation;
}
BodyHandle2D TilemapCollision2D::GetBodyHandle() const { std::lock_guard lock(m_state->mutex); return m_state->body; }
std::vector<ShapeHandle2D> TilemapCollision2D::GetShapeHandles() const { std::lock_guard lock(m_state->mutex); return m_state->shapes; }
uint64_t TilemapCollision2D::GetGeneration() const { std::lock_guard lock(m_state->mutex); return m_state->generation; }
uint64_t TilemapCollision2D::GetPublishedGeneration() const { std::lock_guard lock(m_state->mutex); return m_state->publishedGeneration; }
}
