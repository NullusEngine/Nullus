#pragma once
#include "CompositeGeometry2D.h"
#include <Guid.h>

namespace NLS::Physics
{
struct CollisionTransform2D
{
    Maths::Vector2 position,axisX{1,0},axisY{0,1};
};
struct TileCollisionProperties2D
{
    NLS::Guid material;
    uint64_t materialRevision=0;
    float friction=0.5f,restitution=0;
    uint32_t layers=1,collisionMask=~0u;
    bool trigger=false,oneWay=false;
};
struct TileCollisionCell2D
{
    uint32_t x=0,y=0;
    // Empty polygons mean a full cell rectangle. Contours use local meters.
    std::vector<CompositePolygon2D> polygons;
    CollisionTransform2D transform;
    TileCollisionProperties2D properties;
};
struct TileCollisionChunk2D
{
    int32_t x=0,y=0;
    uint64_t revision=0;
    std::vector<TileCollisionCell2D> cells;
};
struct TilemapCollisionSettings2D
{
    NLS::Guid source;
    uint64_t owner=0;
    uint32_t chunkWidth=16,chunkHeight=16;
    Maths::Vector2 cellSize{1,1};
    CollisionTransform2D transform;
};
enum class TilemapUpdateStatus2D : uint8_t { Queued,Stale,Invalid };
enum class TilemapPublishStatus2D : uint8_t { Applied,Unchanged,Stale,Invalid,WorldExpired };
class TilemapCollisionInput2D;
class PreparedTilemapCollision2D;

// An input is an owned immutable copy: capture on the game thread, build in a
// background task, publish at a safe mutation boundary. Source identity and
// generation reject results made obsolete by edits or deleted chunks.
// The content adapter resolves material coefficients and converts pixels to
// meters before enqueueing. No engine resource/scene/backend types are stored.
class NLS_PHYSICS_API TilemapCollision2D final
{
public:
    static std::unique_ptr<TilemapCollision2D> Create(const std::shared_ptr<PhysicsWorld2D>& world,
        const TilemapCollisionSettings2D& settings,std::string& error);
    ~TilemapCollision2D();
    TilemapCollision2D(const TilemapCollision2D&)=delete;
    TilemapCollision2D& operator=(const TilemapCollision2D&)=delete;
    TilemapUpdateStatus2D QueueChunk(TileCollisionChunk2D chunk,std::string& error);
    TilemapUpdateStatus2D QueueRemoval(int32_t chunkX,int32_t chunkY,uint64_t revision,std::string& error);
    std::shared_ptr<const TilemapCollisionInput2D> Capture() const;
    static std::shared_ptr<const PreparedTilemapCollision2D> Build(
        const std::shared_ptr<const TilemapCollisionInput2D>& input,std::string& error);
    TilemapPublishStatus2D Publish(const std::shared_ptr<const PreparedTilemapCollision2D>& prepared,std::string& error);
    // Publish, Release and destruction require a safe owning-thread phase.
    // Release retained query views on the same thread first.
    void Release();
    BodyHandle2D GetBodyHandle() const;
    std::vector<ShapeHandle2D> GetShapeHandles() const;
    uint64_t GetGeneration() const;
    uint64_t GetPublishedGeneration() const;
private:
    struct State;
    explicit TilemapCollision2D(std::unique_ptr<State> state);
    std::unique_ptr<State> m_state;
};
}
