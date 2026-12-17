// Included by PhysicsWorld.cpp after the private world and SDK records.
namespace
{
PxJoint* MakeJoint3D(PxPhysics& physics,PxRigidActor* a,PxRigidActor* b,const JointSettings3D& s)
{
    const auto first=Pose(s.anchor,s.rotation),second=Pose(s.connectedAnchor,s.connectedRotation);
    switch(s.type)
    {
    case JointType3D::Fixed: return PxFixedJointCreate(physics,a,first,b,second);
    case JointType3D::Hinge: return PxRevoluteJointCreate(physics,a,first,b,second);
    case JointType3D::Distance: case JointType3D::Spring: return PxDistanceJointCreate(physics,a,first,b,second);
    case JointType3D::Point: return PxSphericalJointCreate(physics,a,first,b,second);
    case JointType3D::Slider: case JointType3D::ConeTwist: case JointType3D::SixDof: return PxD6JointCreate(physics,a,first,b,second);
    }
    return nullptr;
}
void ConfigureJoint3D(PxJoint& native,const JointSettings3D& s)
{
    native.setLocalPose(PxJointActorIndex::eACTOR0,Pose(s.anchor,s.rotation));
    native.setLocalPose(PxJointActorIndex::eACTOR1,Pose(s.connectedAnchor,s.connectedRotation));
    native.setConstraintFlag(PxConstraintFlag::eCOLLISION_ENABLED,s.collideConnected);
    native.setBreakForce(s.breakForce,s.breakTorque);
    switch(s.type)
    {
    case JointType3D::Fixed: break;
    case JointType3D::Hinge:
    {
        auto& joint=static_cast<PxRevoluteJoint&>(native);
        joint.setLimit(PxJointAngularLimitPair(s.lowerLimit,s.upperLimit));
        joint.setRevoluteJointFlag(PxRevoluteJointFlag::eLIMIT_ENABLED,s.enableLimit);
        joint.setDriveVelocity(s.motorSpeed); joint.setDriveForceLimit(s.maxMotorForce);
        joint.setRevoluteJointFlag(PxRevoluteJointFlag::eDRIVE_ENABLED,s.enableMotor);
        joint.setRevoluteJointFlag(PxRevoluteJointFlag::eDRIVE_FREESPIN,s.motorFreeSpin);
        break;
    }
    case JointType3D::Distance: case JointType3D::Spring:
    {
        auto& joint=static_cast<PxDistanceJoint&>(native);
        joint.setMinDistance(s.enableLimit?s.minDistance:s.distance);
        joint.setMaxDistance(s.enableLimit?s.maxDistance:s.distance);
        joint.setTolerance(s.tolerance); joint.setStiffness(s.stiffness); joint.setDamping(s.damping);
        joint.setDistanceJointFlag(PxDistanceJointFlag::eMIN_DISTANCE_ENABLED,true);
        joint.setDistanceJointFlag(PxDistanceJointFlag::eMAX_DISTANCE_ENABLED,true);
        joint.setDistanceJointFlag(PxDistanceJointFlag::eSPRING_ENABLED,s.type==JointType3D::Spring);
        break;
    }
    case JointType3D::Point:
    {
        auto& joint=static_cast<PxSphericalJoint&>(native);
        joint.setLimitCone(PxJointLimitCone(s.swingY,s.swingZ));
        joint.setSphericalJointFlag(PxSphericalJointFlag::eLIMIT_ENABLED,s.enableLimit); break;
    }
    case JointType3D::Slider: case JointType3D::ConeTwist: case JointType3D::SixDof:
    {
        auto& joint=static_cast<PxD6Joint&>(native); auto motion=s.motion;
        if(s.type!=JointType3D::SixDof)
        {
            motion.fill(JointMotion::Locked);
            if(s.type==JointType3D::Slider) motion[0]=s.enableLimit?JointMotion::Limited:JointMotion::Free;
            else for(size_t i=3;i<6;++i) motion[i]=s.enableLimit?JointMotion::Limited:JointMotion::Free;
        }
        for(uint32_t i=0;i<6;++i) joint.setMotion(static_cast<PxD6Axis::Enum>(i),static_cast<PxD6Motion::Enum>(motion[i]));
        const float lower[3]={s.linearLower.x,s.linearLower.y,s.linearLower.z},upper[3]={s.linearUpper.x,s.linearUpper.y,s.linearUpper.z};
        for(uint32_t i=0;i<3;++i) joint.setLinearLimit(static_cast<PxD6Axis::Enum>(i),
            PxJointLinearLimitPair(PxTolerancesScale{},s.type==JointType3D::Slider?s.lowerLimit:lower[i],s.type==JointType3D::Slider?s.upperLimit:upper[i]));
        joint.setTwistLimit(PxJointAngularLimitPair(s.twistLower,s.twistUpper));
        joint.setSwingLimit(PxJointLimitCone(s.swingY,s.swingZ));
        const bool slerp=s.type==JointType3D::SixDof && s.drives[6].enabled;
        joint.setAngularDriveConfig(slerp?PxD6AngularDriveConfig::eSLERP:PxD6AngularDriveConfig::eSWING_TWIST);
        constexpr PxD6Drive::Enum nativeDrives[]={PxD6Drive::eX,PxD6Drive::eY,PxD6Drive::eZ,PxD6Drive::eTWIST,PxD6Drive::eSWING1,PxD6Drive::eSWING2,PxD6Drive::eSLERP};
        for(uint32_t i=0;i<7;++i)
        {
            if((i>=3 && i<6 && slerp) || (i==6 && !slerp)) continue;
            auto drive=s.type==JointType3D::SixDof?s.drives[i]:JointDrive3D{};
            if(s.type==JointType3D::Slider && i==0 && s.enableMotor) drive={0,1e6f,s.maxMotorForce,true,false};
            joint.setDrive(nativeDrives[i],PxD6JointDrive(drive.enabled?drive.stiffness:0,drive.enabled?drive.damping:0,drive.enabled?drive.forceLimit:0,drive.acceleration));
        }
        joint.setDrivePosition(Pose(s.drivePosition,s.driveRotation));
        joint.setDriveVelocity(s.type==JointType3D::Slider?PxVec3(s.motorSpeed,0,0):ToNative(s.linearVelocity),ToNative(s.angularVelocity));
        break;
    }
    }
}
}
void PhysicsWorld::State::SetJointSuppression(BodyHandle first,BodyHandle second,bool suppress)
{
    if(!second.IsValid()) return;
    if(second<first) std::swap(first,second);
    if(suppress) ++filtering.jointSuppressed[{first,second}];
    else if(auto found=filtering.jointSuppressed.find({first,second}); found!=filtering.jointSuppressed.end() && --found->second==0) filtering.jointSuppressed.erase(found);
}
bool PhysicsWorld::State::RemoveJoint(JointHandle handle)
{
    const auto* record=Find(handle); if(!record) return false;
    const auto first=record->first,second=record->second; const bool refilter=!record->settings.collideConnected;
    if(refilter && !record->sample.broken) SetJointSuppression(first,second,false);
    joints[handle.index].reset(); if(++jointGenerations[handle.index]==0) ++jointGenerations[handle.index];
    if(refilter) for(auto body:{first,second}) if(auto* value=Find(body)) Refilter(*value);
    freeJoints.push_back(handle.index); --jointCount; ++topologyRevision; return true;
}
void PhysicsWorld::State::CollectJointEvents()
{
    for(const auto& record:joints) if(record)
    {
        auto& sample=record->sample; sample.stepIndex=statistics.stepIndex; sample.hasReactionData=false; sample.force={}; sample.torque={};
        if(sample.broken) continue;
        const auto* a=Find(record->first); const auto* b=Find(record->second);
        sample.anchor=FromNative((a->actor->getGlobalPose()*record->native->getLocalPose(PxJointActorIndex::eACTOR0)).p);
        const auto connected=record->native->getLocalPose(PxJointActorIndex::eACTOR1);
        sample.connectedAnchor=FromNative(b?(b->actor->getGlobalPose()*connected).p:connected.p);
        const auto awake=[](const BodyRecord* body) { return body && body->settings.dynamic && !body->settings.kinematic && !body->actor->is<PxRigidDynamic>()->isSleeping(); };
        auto* constraint=record->native->getConstraint();
        if(constraint->getFlags().isSet(PxConstraintFlag::eBROKEN))
        {
            sample.broken=true; jointEvents.push_back(sample); ++topologyRevision;
            if(!record->settings.collideConnected) SetJointSuppression(record->first,record->second,false);
            record->native->setConstraintFlag(PxConstraintFlag::eCOLLISION_ENABLED,true);
            for(auto body:{record->first,record->second}) if(auto* value=Find(body)) Refilter(*value);
        }
        else if(awake(a) || awake(b))
        {
            PxVec3 force,torque; constraint->getForce(force,torque);
            sample.force=FromNative(force); sample.torque=FromNative(torque);
            sample.hasReactionData=force.isFinite() && torque.isFinite();
        }
    }
}
JointHandle PhysicsWorld::CreateJoint(BodyHandle first,BodyHandle second,const JointSettings3D& settings,std::string& error)
{
    if(!ValidateJointSettings(settings,error)) return {};
    std::unique_lock lock(m_state->mutex); auto* a=m_state->Find(first); auto* b=m_state->Find(second);
    if(!a || (second!=BodyHandle{} && !b) || first==second ||
        (!(a->settings.dynamic && !a->settings.kinematic) && !(b && b->settings.dynamic && !b->settings.kinematic)))
    { error="Joint endpoints must belong to this world and include a dynamic body; only the second may be the world anchor."; return {}; }
    auto record=std::make_unique<JointRecord3D>(); record->first=first; record->second=second; record->settings=settings;
    record->native=MakeJoint3D(*m_state->sdk->physics,a->actor,b?b->actor:nullptr,settings);
    if(!record->native) { error="PhysX rejected the joint."; return {}; }
    ConfigureJoint3D(*record->native,settings);
    uint32_t index;
    if(m_state->freeJoints.empty())
    {
        index=uint32_t(m_state->joints.size()); m_state->joints.reserve(size_t(index)+1); m_state->jointGenerations.reserve(size_t(index)+1);
        m_state->joints.push_back(nullptr); m_state->jointGenerations.push_back(1);
    }
    else { index=m_state->freeJoints.back(); m_state->freeJoints.pop_back(); }
    const JointHandle handle{m_state->world,index,m_state->jointGenerations[index]}; record->handle=handle;
    record->native->userData=record.get(); record->sample.joint=handle; record->sample.first=first; record->sample.second=second;
    record->sample.owner=settings.owner; record->sample.stepIndex=m_state->statistics.stepIndex;
    m_state->joints[index]=std::move(record); ++m_state->jointCount; ++m_state->topologyRevision;
    if(!settings.collideConnected) m_state->SetJointSuppression(first,second,true);
    for(auto* body:{a,b}) if(body) m_state->Refilter(*body);
    error.clear(); return handle;
}
bool PhysicsWorld::UpdateJoint(JointHandle handle,const JointSettings3D& settings,std::string& error)
{
    if(!ValidateJointSettings(settings,error)) return false;
    std::unique_lock lock(m_state->mutex); auto* record=m_state->Find(handle);
    if(!record || record->sample.broken || record->settings.type!=settings.type)
    { error="Joint is stale, foreign, broken or has a different type; create a replacement to change type."; return false; }
    if(settings==record->settings) { error.clear(); return true; }
    const bool refilter=record->settings.collideConnected!=settings.collideConnected;
    if(refilter) m_state->SetJointSuppression(record->first,record->second,!settings.collideConnected);
    ConfigureJoint3D(*record->native,settings); record->settings=settings; record->sample.owner=settings.owner;
    record->sample.hasReactionData=false; ++m_state->topologyRevision;
    for(auto body:{record->first,record->second}) if(auto* value=m_state->Find(body))
    {
        if(refilter) m_state->Refilter(*value);
        else if(value->settings.dynamic && !value->settings.kinematic) value->actor->is<PxRigidDynamic>()->wakeUp();
    }
    error.clear(); return true;
}
bool PhysicsWorld::Remove(JointHandle handle) { std::unique_lock lock(m_state->mutex); return m_state->RemoveJoint(handle); }
bool PhysicsWorld::IsValid(JointHandle handle) const { std::shared_lock lock(m_state->mutex); return m_state->Find(handle)!=nullptr; }
bool PhysicsWorld::GetJointState(JointHandle handle,JointState3D& output) const
{
    std::shared_lock lock(m_state->mutex); const auto* record=m_state->Find(handle); if(!record) return false;
    auto value=record->sample; const auto* first=m_state->Find(record->first); const auto* second=m_state->Find(record->second);
    const auto a=record->native->getLocalPose(PxJointActorIndex::eACTOR0),b=record->native->getLocalPose(PxJointActorIndex::eACTOR1);
    value.anchor=FromNative((first->actor->getGlobalPose()*a).p); value.connectedAnchor=FromNative(second?(second->actor->getGlobalPose()*b).p:b.p);
    output=value; return true;
}
bool PhysicsWorld::GetJointSettings(JointHandle handle,JointSettings3D& output) const
{ std::shared_lock lock(m_state->mutex); const auto* record=m_state->Find(handle); if(!record) return false; output=record->settings; return true; }
uint32_t PhysicsWorld::GetJointCount() const { std::shared_lock lock(m_state->mutex); return m_state->jointCount; }
std::vector<JointState3D> PhysicsWorld::TakeJointBreakEvents()
{ std::unique_lock lock(m_state->mutex); auto events=std::move(m_state->jointEvents); m_state->jointEvents.clear(); return events; }
