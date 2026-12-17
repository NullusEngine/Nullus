// Private PhysX CCT adapter. Position is the foot, including the contact envelope.
namespace
{
Maths::Vector3 CharacterFoot3D(const PxController& controller)
{ const auto p=controller.getFootPosition(); return {float(p.x),float(p.y),float(p.z)}; }
bool CharacterPoint3D(Maths::Vector3 p)
{ return Finite(p) && std::abs(p.x)<=1e6f && std::abs(p.y)<=1e6f && std::abs(p.z)<=1e6f; }
template<class Record>
uint32_t CharacterSlot(std::vector<std::unique_ptr<Record>>& records,std::vector<uint32_t>& generations,std::vector<uint32_t>& free)
{
    if(!free.empty()) { const auto index=free.back(); free.pop_back(); return index; }
    const auto index=uint32_t(records.size()); records.reserve(size_t(index)+1); generations.reserve(size_t(index)+1);
    records.push_back(nullptr); generations.push_back(1); return index;
}
}
void PhysicsWorld::State::SetCharacterFoot(CharacterRecord3D& record,Maths::Vector3 foot,bool keepVelocity)
{
    record.native->setFootPosition(PxExtendedVec3(foot.x,foot.y,foot.z));
    auto pose=record.native->getActor()->getGlobalPose(); const auto center=record.native->getPosition(); pose.p={float(center.x),float(center.y),float(center.z)};
    record.native->getActor()->setGlobalPose(pose); record.native->invalidateCache();
    record.sample.position=foot; record.sample.grounded=false; record.sample.hasGroundData=false; record.sample.groundBody={}; record.sample.groundShape={};
    record.pendingJump=-1; if(!keepVelocity) { record.desired={}; record.verticalVelocity=0; record.sample.velocity={}; }
    if(++record.sample.poseRevision==0) ++record.sample.poseRevision;
    if(auto* body=Find(record.sample.body)) { ++body->poseRevision; body->characterVelocity=record.sample.velocity; }
}
bool PhysicsWorld::State::RemoveCharacter(CharacterHandle handle)
{
    const auto* record=Find(handle); if(!record) return false; const auto body=record->sample.body; const auto shape=record->sample.shape;
    for(const auto& joint:joints) if(joint && (joint->first==body || joint->second==body)) RemoveJoint(joint->handle);
    std::erase_if(filtering.ignored,[&](const auto& pair){return pair.first==body || pair.second==body;});
    if(auto* owned=Find(body)) owned->actor=nullptr;
    characters[handle.index].reset(); if(++characterGenerations[handle.index]==0) ++characterGenerations[handle.index]; freeCharacters.push_back(handle.index); --characterCount;
    shapes[shape.index].reset(); if(++shapeGenerations[shape.index]==0) ++shapeGenerations[shape.index]; freeShapes.push_back(shape.index);
    bodies[body.index].reset(); if(++generations[body.index]==0) ++generations[body.index]; freeBodies.push_back(body.index);
    --statistics.bodyCount; --statistics.shapeCount; ++topologyRevision; scene->flushQueryUpdates(); return true;
}
void PhysicsWorld::State::UpdateCharacters(float delta)
{
    if(!controllerManager || delta<1e-6f) return;
    controllerManager->computeInteractions(delta);
    for(const auto& value:characters) if(value)
    {
        auto& record=*value; auto& state=record.sample; const auto& s=record.settings;
        record.hits.clear(); state.hitsTruncated=false; state.lastMoveValid=true; record.previousFoot=CharacterFoot3D(*record.native);
        if(record.cacheRevision!=topologyRevision) { record.native->invalidateCache(); record.cacheRevision=topologyRevision; }
        const float slope=std::cos(s.maxSlopeDegrees*0.017453292519943295f);
        bool grounded=state.grounded;
        if(!grounded && record.verticalVelocity<=0 && s.groundSnapDistance>0)
        {
            PxShape* shape=nullptr; record.native->getActor()->getShapes(&shape,1); PxSweepBuffer hit;
            const auto pose=record.native->getActor()->getGlobalPose()*shape->getLocalPose();
            const auto query=PxQueryFilterData(PxQueryFlag::eSTATIC|PxQueryFlag::eDYNAMIC|PxQueryFlag::ePREFILTER);
            if(scene->sweep(PxCapsuleGeometry(s.radius,(s.height-2*s.radius)*0.5f),pose,PxVec3(0,-1,0),s.groundSnapDistance+s.contactOffset,hit,PxHitFlag::eDEFAULT,query,&record) &&
                hit.hasBlock && !hit.block.hadInitialOverlap() && hit.block.normal.y>=slope) grounded=true;
        }
        const bool jumping=record.pendingJump>=0 && grounded;
        if(jumping) { record.verticalVelocity=record.pendingJump; record.native->invalidateCache(); }
        record.pendingJump=-1;
        record.verticalVelocity=(std::max)(record.verticalVelocity+scene->getGravity().y*s.gravityScale*delta,-s.maxFallSpeed);
        if(grounded && !jumping && record.verticalVelocity<0) record.verticalVelocity=-0.5f;
        const Maths::Vector3 motion{record.desired.x*delta,record.verticalVelocity*delta,record.desired.z*delta};
        if(!CharacterPoint3D(record.previousFoot+motion)) { state.lastMoveValid=false; continue; }
        record.canRide=s.inheritPlatformMotion && !jumping;
        PxControllerFilters filters(nullptr,&record,&record);
        auto flags=record.native->move(ToNative(motion),0,delta,filters);
        if(!jumping && record.verticalVelocity<=0 && grounded && !flags.isSet(PxControllerCollisionFlag::eCOLLISION_DOWN) && s.groundSnapDistance>0)
            flags|=record.native->move(PxVec3(0,-s.groundSnapDistance,0),0,delta,filters);
        state.blockedSides=flags.isSet(PxControllerCollisionFlag::eCOLLISION_SIDES); state.hitCeiling=flags.isSet(PxControllerCollisionFlag::eCOLLISION_UP);
        state.grounded=flags.isSet(PxControllerCollisionFlag::eCOLLISION_DOWN) && !jumping; state.hasGroundData=false; state.groundBody={}; state.groundShape={};
        float best=-1; std::set<BodyHandle> pushed;
        for(auto& hit:record.hits)
        {
            hit.stepIndex=statistics.stepIndex;
            if(hit.hasPointAndNormal && hit.normal.y>=slope && hit.normal.y>best)
            { best=hit.normal.y; state.groundNormal=hit.normal; state.groundPoint=hit.position; state.groundBody=hit.other; state.groundShape=hit.shape; state.hasGroundData=true; }
            auto* other=Find(hit.other);
            if(other && other->settings.dynamic && !other->settings.kinematic && s.pushForce>0 && std::abs(hit.normal.y)<slope && pushed.insert(hit.other).second)
            {
                auto direction=Maths::Vector3{-hit.normal.x,0,-hit.normal.z}; const float length=direction.Length();
                if(length>1e-6f && direction.x*record.desired.x+direction.z*record.desired.z>0)
                    PxRigidBodyExt::addForceAtPos(*other->actor->is<PxRigidDynamic>(),ToNative(direction*(s.pushForce/length)),ToNative(hit.position),PxForceMode::eFORCE);
            }
        }
        if(state.hasGroundData && state.groundNormal.y<slope) state.grounded=false;
        if(state.grounded && record.verticalVelocity<0) record.verticalVelocity=0;
        if(state.hitCeiling && record.verticalVelocity>0) record.verticalVelocity=0;
    }
}
void PhysicsWorld::State::FinishCharacters(float delta)
{
    for(const auto& record:characters) if(record)
    {
        auto& state=record->sample; state.position=CharacterFoot3D(*record->native); state.stepIndex=statistics.stepIndex;
        state.velocity=delta>0?(state.position-record->previousFoot)/delta:Maths::Vector3{};
        if(auto* body=Find(state.body)) body->characterVelocity=state.velocity;
        for(const auto& hit:record->hits) characterHits.push_back(hit);
    }
}
CharacterHandle PhysicsWorld::CreateCharacter(Maths::Vector3 foot,const CharacterSettings& settings,std::string& error)
{
    if(!CharacterPoint3D(foot) || !ValidateCharacterSettings(settings,error)) { if(error.empty()) error="Invalid character foot position."; return {}; }
    std::unique_lock lock(m_state->mutex);
    if(!m_state->controllerManager) { m_state->controllerManager=PxCreateControllerManager(*m_state->scene); if(m_state->controllerManager) m_state->controllerManager->setOverlapRecoveryModule(true); }
    if(!m_state->controllerManager) { error="Cannot create the PhysX controller manager."; return {}; }
    auto record=std::make_unique<CharacterRecord3D>(); auto body=std::make_unique<BodyRecord>(); auto shape=std::make_unique<ShapeRecord>();
    record->settings=settings;
    PxCapsuleControllerDesc desc; desc.radius=settings.radius; desc.height=settings.height-2*settings.radius;
    desc.contactOffset=settings.contactOffset; desc.stepOffset=settings.stepOffset; desc.slopeLimit=std::cos(settings.maxSlopeDegrees*0.017453292519943295f);
    desc.scaleCoeff=1;
    desc.nonWalkableMode=PxControllerNonWalkableMode::ePREVENT_CLIMBING_AND_FORCE_SLIDING; desc.climbingMode=PxCapsuleClimbingMode::eCONSTRAINED;
    desc.material=m_state->material; desc.position=PxExtendedVec3(foot.x,foot.y+settings.height*0.5f+settings.contactOffset,foot.z);
    desc.reportCallback=record.get(); desc.behaviorCallback=record.get(); desc.userData=record.get();
    if(!desc.isValid()) { error="PhysX rejected the capsule controller descriptor."; return {}; }
    record->native=static_cast<PxCapsuleController*>(m_state->controllerManager->createController(desc));
    if(!record->native) { error="PhysX could not allocate the capsule controller."; return {}; }
    const auto ci=CharacterSlot(m_state->characters,m_state->characterGenerations,m_state->freeCharacters);
    const auto bi=CharacterSlot(m_state->bodies,m_state->generations,m_state->freeBodies);
    const auto si=CharacterSlot(m_state->shapes,m_state->shapeGenerations,m_state->freeShapes);
    record->handle={m_state->world,ci,m_state->characterGenerations[ci]}; record->sample.character=record->handle;
    body->handle={m_state->world,bi,m_state->generations[bi]}; body->character=record->handle; body->actor=record->native->getActor(); body->actor->userData=body.get();
    body->settings.dynamic=true; body->settings.kinematic=true; body->settings.useGravity=false; body->settings.position=FromNative(body->actor->getGlobalPose().p);
    const auto q=body->actor->getGlobalPose().q; body->settings.rotation={q.x,q.y,q.z,q.w};
    body->actor->getShapes(&shape->shape,1); shape->handle={m_state->world,si,m_state->shapeGenerations[si]}; shape->body=body->handle;
    shape->settings.layer=settings.layers; shape->settings.collisionMask=settings.collisionMask; shape->settings.owner=settings.owner;
    shape->shape->userData=shape.get(); shape->shape->setSimulationFilterData(PxFilterData(settings.layers,settings.collisionMask,bi,body->handle.generation)); body->shapes.push_back(shape->handle);
    record->sample.body=body->handle; record->sample.shape=shape->handle; record->sample.position=foot; record->sample.owner=settings.owner; record->sample.stepIndex=m_state->statistics.stepIndex;
    auto* state=m_state.get(); auto* own=record.get();
    record->accepts=[state,own](const ShapeRecord& other)
    { return other.body!=own->sample.body && state->filtering.Allows(PxFilterData(own->settings.layers,own->settings.collisionMask,own->sample.body.index,own->sample.body.generation),other.shape->getSimulationFilterData()); };
    const auto handle=record->handle; m_state->bodies[bi]=std::move(body); m_state->shapes[si]=std::move(shape); m_state->characters[ci]=std::move(record);
    ++m_state->statistics.bodyCount; ++m_state->statistics.shapeCount; ++m_state->characterCount; ++m_state->topologyRevision; m_state->scene->flushQueryUpdates(); error.clear(); return handle;
}
bool PhysicsWorld::UpdateCharacter(CharacterHandle handle,const CharacterSettings& settings,std::string& error)
{
    if(!ValidateCharacterSettings(settings,error)) return false;
    std::unique_lock lock(m_state->mutex); auto* record=m_state->Find(handle); if(!record) { error="Stale or foreign character handle."; return false; }
    if(record->settings==settings) { error.clear(); return true; }
    const auto foot=CharacterFoot3D(*record->native); const auto old=record->settings; record->settings=settings;
    if(settings.radius>old.radius || settings.height>old.height || settings.contactOffset>old.contactOffset)
    {
        PxOverlapBufferN<1> hit; const auto actorPose=record->native->getActor()->getGlobalPose(); auto target=actorPose;
        target.p=ToNative(foot+Maths::Vector3{0,settings.height*0.5f+settings.contactOffset,0});
        const auto query=PxQueryFilterData(PxQueryFlag::eSTATIC|PxQueryFlag::eDYNAMIC|PxQueryFlag::ePREFILTER);
        if(m_state->scene->overlap(PxCapsuleGeometry(settings.radius,(settings.height-2*settings.radius)*0.5f),target,hit,query,record))
        { record->settings=old; error="Character expansion overlaps committed geometry."; return false; }
    }
    record->native->setRadius(settings.radius); record->native->resize(settings.height-2*settings.radius);
    record->native->setContactOffset(settings.contactOffset); record->native->setStepOffset(settings.stepOffset); record->native->setSlopeLimit(std::cos(settings.maxSlopeDegrees*0.017453292519943295f));
    auto* shape=m_state->Find(record->sample.shape); shape->settings.layer=settings.layers; shape->settings.collisionMask=settings.collisionMask; shape->settings.owner=settings.owner;
    shape->shape->setSimulationFilterData(PxFilterData(settings.layers,settings.collisionMask,record->sample.body.index,record->sample.body.generation));
    record->sample.owner=settings.owner; m_state->SetCharacterFoot(*record,foot,true); ++m_state->topologyRevision; m_state->Refilter(*m_state->Find(record->sample.body)); error.clear(); return true;
}
bool PhysicsWorld::Remove(CharacterHandle handle) { std::unique_lock lock(m_state->mutex); return m_state->RemoveCharacter(handle); }
bool PhysicsWorld::IsValid(CharacterHandle handle) const { std::shared_lock lock(m_state->mutex); return m_state->Find(handle)!=nullptr; }
bool PhysicsWorld::GetCharacterState(CharacterHandle handle,CharacterState3D& output) const
{ std::shared_lock lock(m_state->mutex); const auto* record=m_state->Find(handle); if(!record) return false; output=record->sample; return true; }
bool PhysicsWorld::GetCharacterSettings(CharacterHandle handle,CharacterSettings& output) const
{ std::shared_lock lock(m_state->mutex); const auto* record=m_state->Find(handle); if(!record) return false; output=record->settings; return true; }
bool PhysicsWorld::SetCharacterVelocity(CharacterHandle handle,Maths::Vector3 velocity)
{
    if(!Finite(velocity) || std::abs(velocity.y)>1e-6f) return false;
    std::unique_lock lock(m_state->mutex); auto* record=m_state->Find(handle); if(!record || velocity.LengthSquared()>record->settings.maxSpeed*record->settings.maxSpeed) return false; record->desired=velocity; return true;
}
bool PhysicsWorld::JumpCharacter(CharacterHandle handle,float speed)
{
    if(!std::isfinite(speed) || speed>1000 || (speed<0 && speed!=-1)) return false;
    std::unique_lock lock(m_state->mutex); auto* record=m_state->Find(handle); if(!record) return false; record->pendingJump=speed<0?record->settings.jumpSpeed:speed; return true;
}
bool PhysicsWorld::TeleportCharacter(CharacterHandle handle,Maths::Vector3 foot,bool keepVelocity)
{
    if(!CharacterPoint3D(foot)) return false;
    std::unique_lock lock(m_state->mutex); auto* record=m_state->Find(handle); if(!record) return false; m_state->SetCharacterFoot(*record,foot,keepVelocity); m_state->scene->flushQueryUpdates(); return true;
}
uint32_t PhysicsWorld::GetCharacterCount() const { std::shared_lock lock(m_state->mutex); return m_state->characterCount; }
std::vector<CharacterHit3D> PhysicsWorld::TakeCharacterHits()
{ std::unique_lock lock(m_state->mutex); auto result=std::move(m_state->characterHits); m_state->characterHits.clear(); return result; }
