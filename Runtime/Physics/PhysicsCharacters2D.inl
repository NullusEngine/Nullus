// Capsule queries + Box2D plane solver. No independent simulation clock.
namespace
{
bool CharacterPoint2D(Maths::Vector2 p) { return Finite(p) && std::abs(p.x)<=1e6f && std::abs(p.y)<=1e6f; }
b2Capsule CharacterCapsule2D(const CharacterSettings& s,bool envelope=true)
{
    const float half=(s.height-2*s.radius)*0.5f;
    return {{0,-half},{0,half},s.radius+(envelope?s.contactOffset:0)};
}
b2Pos CharacterOrigin2D(Maths::Vector2 foot,const CharacterSettings& s)
{ return b2ToPos(Native(foot+Maths::Vector2{0,s.height*0.5f+s.contactOffset})); }
struct CharacterQuery2D
{
    CharacterRecord2D& character;
    b2Pos origin{};
    b2Capsule capsule{};
    b2Vec2 translation{};
    std::vector<CharacterPlane2D> planes;
    float fraction=1;
    Maths::Vector2 normal,point;
    ShapeHandle2D shape;
    bool occupied=false;
    static const ShapeRecord2D* Shape(b2ShapeId id)
    { return b2Shape_IsValid(id)?static_cast<const ShapeRecord2D*>(b2Shape_GetUserData(id)):nullptr; }
    bool Add(const ShapeRecord2D& shape,b2Vec2 normal,float offset,b2Vec2 point)
    {
        if(!character.accepts(shape,normal)) return true;
        if(planes.size()>=128) { character.sample.hitsTruncated=true; return false; }
        for(const auto& plane:planes) if(plane.shape==shape.handle) return true;
        CharacterPlane2D plane; plane.shape=shape.handle; plane.point=Engine(b2ToVec2(b2OffsetPos(origin,point)));
        const auto body=b2Shape_GetBody(shape.native);
        plane.top=b2ToVec2(b2Body_GetPosition(body)).y+ShapeProjection2D(shape.native,b2InvRotateVector(b2Body_GetRotation(body),{0,1}),true);
        plane.collision.plane={normal,offset}; plane.collision.pushLimit=std::numeric_limits<float>::max(); plane.collision.clipVelocity=true; planes.push_back(plane); return true;
    }
    static bool Plane(b2ShapeId id,const b2PlaneResult* result,void* context)
    {
        auto& query=*static_cast<CharacterQuery2D*>(context); const auto* shape=Shape(id);
        return !shape || !result->hit || query.Add(*shape,result->plane.normal,result->plane.offset,result->point);
    }
    static bool Deep(b2ShapeId id,void* context)
    {
        auto& query=*static_cast<CharacterQuery2D*>(context); const auto* shape=Shape(id); if(!shape || !query.character.accepts(*shape,{})) return true;
        for(const auto& old:query.planes) if(old.shape==shape->handle) return true;
        const auto body=b2Shape_GetBody(id); const b2Transform xf{b2SubPos(b2Body_GetPosition(body),query.origin),b2Body_GetRotation(body)};
        const auto inverse=b2InvMulTransforms(xf,b2Transform_identity); b2LocalManifold manifold{}; bool reversed=false;
        switch(b2Shape_GetType(id))
        {
        case b2_circleShape: { auto target=b2Shape_GetCircle(id); manifold=b2CollideCapsuleAndCircle(&query.capsule,&target,xf); reversed=true; break; }
        case b2_capsuleShape: { auto target=b2Shape_GetCapsule(id); manifold=b2CollideCapsules(&target,&query.capsule,inverse); break; }
        case b2_polygonShape: { auto target=b2Shape_GetPolygon(id); manifold=b2CollidePolygonAndCapsule(&target,&query.capsule,inverse); break; }
        case b2_segmentShape: { auto target=b2Shape_GetSegment(id); manifold=b2CollideSegmentAndCapsule(&target,&query.capsule,inverse); break; }
        case b2_chainSegmentShape: { auto target=b2Shape_GetChainSegment(id); b2SimplexCache cache{}; manifold=b2CollideChainSegmentAndCapsule(&target,&query.capsule,inverse,&cache); break; }
        default: return true;
        }
        if(!manifold.pointCount) return true;
        float separation=manifold.points[0].separation; for(int i=1;i<manifold.pointCount;++i) separation=(std::min)(separation,manifold.points[i].separation);
        const auto normal=reversed?b2MulSV(-1,manifold.normal):b2RotateVector(xf.q,manifold.normal);
        if(separation>0.005f || b2LengthSquared(normal)<0.5f) return true;
        return query.Add(*shape,normal,-separation,reversed?manifold.points[0].point:b2TransformPoint(xf,manifold.points[0].point));
    }
    static float Cast(b2ShapeId id,b2Pos point,b2Vec2 normal,float fraction,void* context)
    {
        auto& query=*static_cast<CharacterQuery2D*>(context); const auto* shape=Shape(id);
        if(!shape || b2LengthSquared(normal)<0.5f || b2Dot(normal,query.translation)>=-1e-8f || !query.character.accepts(*shape,normal)) return -1;
        if(fraction<query.fraction || (fraction==query.fraction && shape->handle<query.shape))
        { query.fraction=fraction; query.normal=Engine(normal); query.point=Engine(b2ToVec2(point)); query.shape=shape->handle; }
        return query.fraction;
    }
    static bool Overlap(b2ShapeId id,void* context)
    { auto& query=*static_cast<CharacterQuery2D*>(context); const auto* shape=Shape(id); if(shape && query.character.accepts(*shape,{})) { query.occupied=true; return false; } return true; }
};
b2QueryFilter CharacterFilter2D(const CharacterRecord2D& record) { return {kQueryCategory,record.settings.collisionMask}; }
std::vector<CharacterPlane2D> CharacterPlanes2D(b2WorldId world,CharacterRecord2D& record,Maths::Vector2 foot)
{
    CharacterQuery2D query{record}; query.origin=CharacterOrigin2D(foot,record.settings); query.capsule=CharacterCapsule2D(record.settings);
    b2World_CollideMover(world,query.origin,&query.capsule,CharacterFilter2D(record),CharacterQuery2D::Plane,&query);
    const auto& capsule=query.capsule; const b2Vec2 radius{capsule.radius,capsule.radius};
    const b2AABB bounds{b2Sub(b2Min(capsule.center1,capsule.center2),radius),b2Add(b2Max(capsule.center1,capsule.center2),radius)};
    b2World_OverlapAABB(world,query.origin,bounds,CharacterFilter2D(record),CharacterQuery2D::Deep,&query); return std::move(query.planes);
}
CharacterQuery2D CharacterCast2D(b2WorldId world,CharacterRecord2D& record,Maths::Vector2 foot,Maths::Vector2 delta)
{
    CharacterQuery2D query{record}; query.origin=CharacterOrigin2D(foot,record.settings); query.capsule=CharacterCapsule2D(record.settings);
    const auto proxy=b2MakeProxy(&query.capsule.center1,2,query.capsule.radius);
    query.translation=Native(delta);
    b2World_CastShape(world,query.origin,&proxy,Native(delta),CharacterFilter2D(record),CharacterQuery2D::Cast,&query); return query;
}
void CharacterHitFromPlane2D(CharacterRecord2D& record,const CharacterPlane2D& plane)
{
    if(record.hits.size()>=128) { record.sample.hitsTruncated=true; return; }
    CharacterHit2D hit; hit.character=record.handle; hit.owner=record.settings.owner; hit.shape=plane.shape;
    hit.position=plane.point; hit.normal=Engine(plane.collision.plane.normal); hit.hasPointAndNormal=true; record.hits.push_back(hit);
}
Maths::Vector2 MoveCapsule2D(b2WorldId world,CharacterRecord2D& record,Maths::Vector2 foot,Maths::Vector2 target)
{
    const float slope=std::cos(record.settings.maxSlopeDegrees*0.017453292519943295f);
    for(int iteration=0;iteration<8;++iteration)
    {
        auto planes=CharacterPlanes2D(world,record,foot); if(record.sample.hitsTruncated) { record.sample.lastMoveValid=false; return foot; }
        std::vector<b2CollisionPlane> native; native.reserve(planes.size()*2);
        for(const auto& plane:planes) native.push_back(plane.collision);
        for(const auto& plane:planes)
        {
            const auto n=plane.collision.plane.normal;
            if(n.y>0 && n.y<slope && n.x*target.x<0 && plane.top-foot.y>record.settings.stepOffset+0.006f)
                native.push_back({{{n.x>0?1.f:-1.f,0},0},std::numeric_limits<float>::max(),0,true});
        }
        const auto solved=b2SolvePlanes(Native(target),native.data(),int(native.size()));
        for(size_t i=0;i<planes.size();++i) if(native[i].push>0)
        {
            const auto n=planes[i].collision.plane.normal;
            if(std::abs(n.x)>0.1f && n.y<slope) record.sample.blockedSides=true;
            if(n.y<-0.1f && target.y>0) record.sample.hitCeiling=true;
            CharacterHitFromPlane2D(record,planes[i]);
        }
        const auto delta=Engine(solved.delta); if(!Finite(delta) || delta.Length()>1e6f || !CharacterPoint2D(foot+delta)) { record.sample.lastMoveValid=false; return foot; }
        if(delta.LengthSquared()<1e-12f) return foot;
        const auto hit=CharacterCast2D(world,record,foot,delta); foot+=delta*hit.fraction;
        if(hit.fraction>=1) return foot;
        if(std::abs(hit.normal.x)>0.1f && hit.normal.y<slope) record.sample.blockedSides=true;
        if(hit.normal.y<-0.1f) record.sample.hitCeiling=true;
        CharacterPlane2D plane; plane.shape=hit.shape; plane.point=hit.point; plane.collision.plane.normal=Native(hit.normal); CharacterHitFromPlane2D(record,plane);
        target=delta*(1-hit.fraction); const float into=target.x*hit.normal.x+target.y*hit.normal.y;
        if(into<0) target-=hit.normal*into;
        if(target.LengthSquared()<1e-12f) return foot;
    }
    return foot;
}
bool CharacterGround2D(b2WorldId world,CharacterRecord2D& record,Maths::Vector2 foot,float reach,CharacterPlane2D& result,float& distance)
{
    const float probe=(std::max)(reach,0.01f); const float slope=std::cos(record.settings.maxSlopeDegrees*0.017453292519943295f);
    const auto walkable=[&](b2Vec2 normal,float top)
    {
        // A capsule meets a low step on its rounded edge before it reaches the
        // horizontal face. Keep that real support while climbing the edge.
        return normal.y>=slope || (normal.y>0.01f && record.settings.stepOffset>0 &&
            top>=foot.y-0.006f && top-foot.y<=record.settings.stepOffset+0.006f);
    };
    // Shape casts omit initial overlap. Preserve a support plane already under
    // the capsule before looking for lower ground, so snapping cannot pull the
    // capsule through a step edge to the floor underneath it.
    bool touching=false; distance=probe+1;
    for(const auto& plane:CharacterPlanes2D(world,record,foot))
    {
        if(!walkable(plane.collision.plane.normal,plane.top)) continue;
        const float value=-plane.collision.plane.offset/plane.collision.plane.normal.y;
        if(value<=0.006f && value>=-record.settings.radius && value<distance)
        { distance=value; result=plane; touching=true; }
    }
    if(touching) return true;
    const auto cast=CharacterCast2D(world,record,foot,{0,-probe});
    float castTop=std::numeric_limits<float>::max();
    if(cast.shape.IsValid() && cast.normal.y<slope)
    {
        // The cast only keeps public identity. Resolve its support plane below
        // when the first hit is a rounded, otherwise non-walkable edge.
        for(const auto& plane:CharacterPlanes2D(world,record,foot-Maths::Vector2{0,probe}))
            if(plane.shape==cast.shape) { castTop=plane.top; break; }
    }
    if(cast.fraction<1 && walkable(Native(cast.normal),castTop))
    {
        distance=probe*cast.fraction; result.shape=cast.shape; result.point=cast.point; result.collision.plane.normal=Native(cast.normal);
        result.collision.plane.offset=(probe-distance)*cast.normal.y; return distance<=reach+0.006f;
    }
    auto planes=CharacterPlanes2D(world,record,foot-Maths::Vector2{0,probe}); bool found=false; distance=probe+1;
    for(const auto& plane:planes)
    {
        const float ny=plane.collision.plane.normal.y; if(!walkable(plane.collision.plane.normal,plane.top)) continue;
        const float value=probe-plane.collision.plane.offset/ny;
        if(value<=reach+0.006f && value>=-record.settings.radius && value<distance) { distance=value; result=plane; found=true; }
    }
    return found;
}
bool CharacterPlacement2D(b2WorldId world,CharacterRecord2D& record,Maths::Vector2 foot)
{
    CharacterQuery2D query{record}; query.capsule=CharacterCapsule2D(record.settings,false); query.origin=CharacterOrigin2D(foot,record.settings);
    const auto proxy=b2MakeProxy(&query.capsule.center1,2,query.capsule.radius);
    b2World_OverlapShape(world,query.origin,&proxy,CharacterFilter2D(record),CharacterQuery2D::Overlap,&query); return !query.occupied;
}
}
void PhysicsWorld2D::State::SetCharacterFoot(CharacterRecord2D& record,Maths::Vector2 foot,bool keepVelocity)
{
    auto* body=Find(record.sample.body); b2Body_SetTransform(body->native,CharacterOrigin2D(foot,record.settings),b2Rot_identity);
    b2Body_SetLinearVelocity(body->native,{}); b2Body_SetAngularVelocity(body->native,0); ++body->poseRevision;
    record.sample.position=foot; record.sample.grounded=false; record.sample.hasGroundData=false; record.sample.groundBody={}; record.sample.groundShape={};
    record.pendingJump=-1; record.carry=false; if(!keepVelocity) { record.desired={}; record.verticalVelocity=0; record.sample.velocity={}; }
    ++record.sample.poseRevision; body->characterVelocity=record.sample.velocity;
}
bool PhysicsWorld2D::State::RemoveCharacter(CharacterHandle2D handle)
{
    const auto* record=Find(handle); if(!record) return false; const auto body=record->sample.body; auto* owned=Find(body);
    for(const auto& joint:joints) if(joint && (joint->first==body || joint->second==body)) RemoveJoint(joint->handle);
    std::erase_if(ignored,[&](const auto& pair){return pair.first==body || pair.second==body;}); oneWayIgnored.erase(body);
    for(auto shape:owned->shapes) { oneWays.erase(shape); shapes[shape.index].reset(); if(++shapeGenerations[shape.index]==0) ++shapeGenerations[shape.index]; freeShapes.push_back(shape.index); }
    b2DestroyBody(owned->native); bodies[body.index].reset(); if(++bodyGenerations[body.index]==0) ++bodyGenerations[body.index]; freeBodies.push_back(body.index);
    characters[handle.index].reset(); if(++characterGenerations[handle.index]==0) ++characterGenerations[handle.index]; freeCharacters.push_back(handle.index); --characterCount; ++topologyRevision; return true;
}
void PhysicsWorld2D::State::UpdateCharacters(float delta)
{
    for(const auto& value:characters) if(value)
    {
        auto& record=*value; auto& state=record.sample; record.previousFoot=state.position; record.hits.clear(); record.carry=false;
        state.blockedSides=false; state.hitCeiling=false; state.hitsTruncated=false; state.lastMoveValid=true;
        CharacterPlane2D ground; float groundDistance=0;
        bool grounded=CharacterGround2D(native,record,state.position,state.grounded?record.settings.groundSnapDistance:0.01f,ground,groundDistance);
        const bool jumping=grounded && record.pendingJump>=0; if(jumping) record.verticalVelocity=record.pendingJump; record.pendingJump=-1;
        record.verticalVelocity=(std::max)(record.verticalVelocity+settings.gravity.y*record.settings.gravityScale*delta,-record.settings.maxFallSpeed);
        if(grounded && !jumping && record.verticalVelocity<0) record.verticalVelocity=-0.5f;
        const Maths::Vector2 requested{record.desired.x*delta,record.verticalVelocity*delta};
        if(!CharacterPoint2D(state.position+requested)) { state.lastMoveValid=false; continue; }
        auto position=MoveCapsule2D(native,record,state.position,requested);
        if(grounded && !jumping && state.blockedSides && record.settings.stepOffset>0 && std::abs(requested.x)>1e-6f)
        {
            const auto up=CharacterCast2D(native,record,state.position,{0,record.settings.stepOffset});
            const auto raised=state.position+Maths::Vector2{0,record.settings.stepOffset};
            const auto across=MoveCapsule2D(native,record,raised,{requested.x,0});
            CharacterPlane2D landing; float down=0;
            if(up.fraction>=1 && std::abs(across.x-raised.x-requested.x)<0.001f && across.y<=raised.y+0.006f &&
                CharacterGround2D(native,record,across,record.settings.stepOffset+record.settings.groundSnapDistance,landing,down) && down>=-0.006f)
            {
                const auto candidate=across-Maths::Vector2{0,(std::max)(0.f,down)};
                if((candidate.x-position.x)*requested.x>1e-8f && candidate.y>state.position.y+0.001f && candidate.y-state.position.y<=record.settings.stepOffset+0.01f && CharacterPlacement2D(native,record,candidate)) position=candidate;
            }
        }
        state.grounded=false; state.hasGroundData=false; state.groundBody={}; state.groundShape={};
        if(record.verticalVelocity<=0 && CharacterGround2D(native,record,position,record.settings.groundSnapDistance,ground,groundDistance) &&
            (grounded || groundDistance<=0.01f))
        {
            if(groundDistance>0) position.y-=groundDistance;
            state.grounded=true; state.hasGroundData=true; state.groundShape=ground.shape; state.groundPoint=ground.point; state.groundNormal=Engine(ground.collision.plane.normal);
            if(const auto* shape=Find(ground.shape)) state.groundBody=shape->body;
            record.verticalVelocity=0;
        }
        if(state.hitCeiling && record.verticalVelocity>0) record.verticalVelocity=0;
        std::set<BodyHandle2D> pushed;
        for(auto& hit:record.hits) if(const auto* shape=Find(hit.shape))
        {
            hit.other=shape->body; hit.otherOwner=shape->settings.owner; hit.subShapeId=shape->settings.subShapeId;
            const auto* body=Find(shape->body);
            if(body && body->settings.type==BodyType2D::Dynamic && record.settings.pushForce>0 && std::abs(hit.normal.x)>0.1f && hit.normal.x*record.desired.x<0 && pushed.insert(shape->body).second)
                b2Body_ApplyForce(body->native,{-hit.normal.x*record.settings.pushForce,0},b2ToPos(Native(hit.position)),true);
        }
        state.position=position; auto* body=Find(state.body); b2Body_SetTransform(body->native,CharacterOrigin2D(position,record.settings),b2Rot_identity);
        b2Body_SetLinearVelocity(body->native,{}); b2Body_SetAngularVelocity(body->native,0);
        if(state.grounded && record.settings.inheritPlatformMotion) if(const auto* support=Find(state.groundBody); support && !support->character.IsValid())
        { record.supportBefore={b2ToVec2(b2Body_GetPosition(support->native)),b2Body_GetRotation(support->native)}; record.carry=true; }
        record.dropRemaining=(std::max)(0.f,record.dropRemaining-delta);
    }
}
void PhysicsWorld2D::State::FinishCharacters(float delta)
{
    for(const auto& value:characters) if(value)
    {
        auto& record=*value; auto& state=record.sample;
        if(record.carry) if(const auto* support=Find(state.groundBody))
        {
            const b2Transform after{b2ToVec2(b2Body_GetPosition(support->native)),b2Body_GetRotation(support->native)};
            const auto local=b2InvTransformPoint(record.supportBefore,Native(state.position)); const auto target=Engine(b2TransformPoint(after,local));
            record.queryIgnoredBody=state.groundBody; state.position=MoveCapsule2D(native,record,state.position,target-state.position); record.queryIgnoredBody={};
            state.groundPoint=Engine(b2TransformPoint(after,b2InvTransformPoint(record.supportBefore,Native(state.groundPoint))));
            state.groundNormal=Engine(b2RotateVector(after.q,b2InvRotateVector(record.supportBefore.q,Native(state.groundNormal))));
            if(auto* body=Find(state.body)) b2Body_SetTransform(body->native,CharacterOrigin2D(state.position,record.settings),b2Rot_identity);
        }
        state.stepIndex=statistics.stepIndex; state.velocity=delta>0?(state.position-record.previousFoot)/delta:Maths::Vector2{};
        if(auto* body=Find(state.body)) body->characterVelocity=state.velocity;
        for(auto hit:record.hits) { hit.stepIndex=statistics.stepIndex; characterHits.push_back(hit); }
    }
}
void PhysicsWorld2D::State::AddCharacterTriggers(std::map<PairKey,ContactEvent2D>& pairs)
{
    for(const auto& record:characters) if(record)
    {
        const auto* own=Find(record->sample.shape); const auto capsule=b2Shape_GetCapsule(own->native); const auto proxy=b2MakeProxy(&capsule.center1,2,capsule.radius);
        struct Context { State* world; const ShapeRecord2D* own; std::map<PairKey,ContactEvent2D>* pairs; } context{this,own,&pairs};
        const auto callback=[](b2ShapeId id,void* data)
        {
            auto& context=*static_cast<Context*>(data); const auto* other=context.world->NativeShape(id);
            if(!other || !other->settings.trigger || other->body==context.own->body) return true;
            ContactEvent2D event; if(context.world->Event(context.own->native,id,true,event)) { const auto key=Key(event); context.pairs->try_emplace(key,event); } return true;
        };
        b2World_OverlapShape(native,b2Body_GetPosition(Find(own->body)->native),&proxy,{kQueryCategory,~uint64_t{0}},callback,&context);
    }
}
CharacterHandle2D PhysicsWorld2D::CreateCharacter(Maths::Vector2 foot,const CharacterSettings& settings,std::string& error)
{
    if(!CharacterPoint2D(foot) || !ValidateCharacterSettings(settings,error)) { if(error.empty()) error="Invalid character foot position."; return {}; }
    const auto batch=BeginMutationBatch(); auto record=std::make_unique<CharacterRecord2D>(); record->settings=settings;
    BodySettings2D body; body.type=BodyType2D::Kinematic; body.position=foot+Maths::Vector2{0,settings.height*0.5f+settings.contactOffset};
    const auto handle=CreateBody(body); if(!handle.IsValid()) { error="Cannot create the character query body."; return {}; }
    ShapeSettings2D shape; shape.layers=settings.layers; shape.collisionMask=settings.collisionMask; shape.owner=settings.owner;
    const auto capsule=AddCapsule(handle,settings.radius,(settings.height-2*settings.radius)*0.5f,shape);
    if(!capsule.IsValid()) { Remove(handle); error="Cannot create the character capsule."; return {}; }
    uint32_t index;
    if(m_state->freeCharacters.empty()) { index=uint32_t(m_state->characters.size()); m_state->characters.push_back(nullptr); m_state->characterGenerations.push_back(1); }
    else { index=m_state->freeCharacters.back(); m_state->freeCharacters.pop_back(); }
    record->handle={m_state->world,index,m_state->characterGenerations[index]}; record->sample.character=record->handle; record->sample.body=handle; record->sample.shape=capsule;
    record->sample.position=foot; record->sample.owner=settings.owner; record->sample.stepIndex=m_state->statistics.stepIndex;
    auto* state=m_state.get(); auto* own=record.get();
    record->accepts=[state,own](const ShapeRecord2D& other,b2Vec2 normal)
    {
        if(other.body==own->sample.body || other.body==own->queryIgnoredBody || other.settings.trigger) return false;
        const auto* source=state->Find(own->sample.shape); if(!source || !state->Allows(*source,other)) return false;
        if(const auto found=state->oneWays.find(other.handle); found!=state->oneWays.end())
        {
            if(own->dropRemaining>0 || state->oneWayIgnored.contains(own->sample.body)) return false;
            if(b2LengthSquared(normal)<0.5f) normal=b2RotateVector(b2Body_GetRotation(state->Find(other.body)->native),b2RotateVector(b2MakeRot(other.settings.rotation),b2Normalize(Native(found->second.normal))));
            if(!state->OneWayAllows(other,*source,normal)) return false;
        }
        return true;
    };
    const auto character=record->handle; m_state->characters[index]=std::move(record); m_state->Find(handle)->character=character; ++m_state->characterCount; ++m_state->topologyRevision; error.clear(); return character;
}
bool PhysicsWorld2D::UpdateCharacter(CharacterHandle2D handle,const CharacterSettings& settings,std::string& error)
{
    if(!ValidateCharacterSettings(settings,error)) return false;
    std::unique_lock lock(m_state->mutex); auto* record=m_state->Find(handle); if(!record) { error="Stale or foreign character handle."; return false; }
    const auto old=record->settings; if(old==settings) { error.clear(); return true; } record->settings=settings;
    if((settings.radius>old.radius || settings.height>old.height || settings.contactOffset>old.contactOffset) && !CharacterPlacement2D(m_state->native,*record,record->sample.position))
    { record->settings=old; error="Character expansion overlaps committed geometry."; return false; }
    auto* shape=m_state->Find(record->sample.shape); auto capsule=CharacterCapsule2D(settings,false); b2Shape_SetCapsule(shape->native,&capsule);
    shape->settings.layers=settings.layers; shape->settings.collisionMask=settings.collisionMask; shape->settings.owner=settings.owner;
    b2Shape_SetFilter(shape->native,{settings.layers,uint64_t(settings.collisionMask)|kQueryCategory,0});
    record->sample.owner=settings.owner; m_state->SetCharacterFoot(*record,record->sample.position,true); ++m_state->topologyRevision; error.clear(); return true;
}
bool PhysicsWorld2D::Remove(CharacterHandle2D handle) { std::unique_lock lock(m_state->mutex); return m_state->RemoveCharacter(handle); }
bool PhysicsWorld2D::IsValid(CharacterHandle2D handle) const { std::shared_lock lock(m_state->mutex); return m_state->Find(handle)!=nullptr; }
bool PhysicsWorld2D::GetCharacterState(CharacterHandle2D handle,CharacterState2D& output) const
{ std::shared_lock lock(m_state->mutex); const auto* record=m_state->Find(handle); if(!record) return false; output=record->sample; return true; }
bool PhysicsWorld2D::GetCharacterSettings(CharacterHandle2D handle,CharacterSettings& output) const
{ std::shared_lock lock(m_state->mutex); const auto* record=m_state->Find(handle); if(!record) return false; output=record->settings; return true; }
bool PhysicsWorld2D::SetCharacterVelocity(CharacterHandle2D handle,Maths::Vector2 velocity)
{
    if(!Finite(velocity) || std::abs(velocity.y)>1e-6f) return false;
    std::unique_lock lock(m_state->mutex); auto* record=m_state->Find(handle); if(!record || std::abs(velocity.x)>record->settings.maxSpeed) return false; record->desired=velocity; return true;
}
bool PhysicsWorld2D::JumpCharacter(CharacterHandle2D handle,float speed)
{
    if(!std::isfinite(speed) || speed>1000 || (speed<0 && speed!=-1)) return false;
    std::unique_lock lock(m_state->mutex); auto* record=m_state->Find(handle); if(!record) return false; record->pendingJump=speed<0?record->settings.jumpSpeed:speed; return true;
}
bool PhysicsWorld2D::DropCharacter(CharacterHandle2D handle,float seconds)
{
    if(!std::isfinite(seconds) || seconds<=0 || seconds>10) return false;
    std::unique_lock lock(m_state->mutex); auto* record=m_state->Find(handle); if(!record) return false;
    record->dropRemaining=seconds; record->sample.grounded=false; record->sample.groundBody={}; record->sample.groundShape={}; record->carry=false; record->verticalVelocity=(std::min)(record->verticalVelocity,-0.5f); ++m_state->topologyRevision; return true;
}
bool PhysicsWorld2D::TeleportCharacter(CharacterHandle2D handle,Maths::Vector2 foot,bool keepVelocity)
{
    if(!CharacterPoint2D(foot)) return false;
    std::unique_lock lock(m_state->mutex); auto* record=m_state->Find(handle); if(!record) return false; m_state->SetCharacterFoot(*record,foot,keepVelocity); return true;
}
uint32_t PhysicsWorld2D::GetCharacterCount() const { std::shared_lock lock(m_state->mutex); return m_state->characterCount; }
std::vector<CharacterHit2D> PhysicsWorld2D::TakeCharacterHits()
{ std::unique_lock lock(m_state->mutex); auto result=std::move(m_state->characterHits); m_state->characterHits.clear(); return result; }
