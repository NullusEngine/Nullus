# Physics and Interaction Overview

PhysX 5.6.1 supports independent body/shape ownership, compounds, dynamics, queries and aggregated collision events. The independent Box2D 3.2.0 world provides bodies, colliders, shape queries and aggregated contact/Trigger events. Both dimensions have collision matrices, ignored body pairs, activation events, constraints and character controllers. One-way 2D surfaces use ordinary and continuous contact preprocessing.

## Static colliders

1. Add **Physics / Collider** to a scene object.
2. Select Box, Sphere, Capsule or Cylinder and configure Half Extents, Radius, Half Height, Center, Layers, Collision Mask, Friction, Restitution and Trigger.
3. Run the scene. Query geometry synchronizes before component updates; moving, disabling, or deleting objects should update or release their query bodies.

Half Extents is half the box size. A 3D Collider attaches to its own or nearest ancestor Rigidbody, stopping at a nested body. Without a Rigidbody it creates a static body. Each shape retains its Collider identity. Rigidbody supports mass, gravity, linear/angular velocity, damping, CCD, motion locks and sleep settings; updating these properties preserves the runtime body identity. A 2D Trigger affects simulation and queries; full 2D Enter/Stay/Exit script events remain pending.

3D Rigidbody Constraints is a mask: position XYZ uses 1/2/4, rotation XYZ uses 8/16/32, and 63 freezes all axes. Auto Mass Properties defaults on and derives center/inertia from actual shapes. Disable it to use Center Of Mass, Inertia Tensor and Mass Frame Rotation. Manual values use meters and kg*m² in the body frame; Transform scale changes geometry without scaling these values. Added fields support serialization, cloning and missing-field defaults; visible Inspector interaction remains unverified.

Start Awake controls initial state and Sleep Threshold controls automatic sleeping. C++ WakeUp, Sleep, ApplyTorque and AddForceAtPosition join existing forces at the safe fixed-step boundary, in order and once. IsSleeping reads the last submitted state. Force, torque and positioned force support Force, Acceleration, Impulse and VelocityChange. Shape rebuilding preserves current sleep state and does not erase an awakened body's velocity by reapplying its initial configuration. Added reflected metadata does not imply complete C# / Lua facade coverage.

## 2D scene components

After rebuilding Editor, the registered component entries are **Physics 2D / Rigidbody** and **Physics 2D / Collider**. Colliders support Box, Circle, Capsule, Polygon, Edge and Chain. Size is the full size in meters, Center is local, and Local Rotation is authored in degrees. Capsule Segment Half Height excludes the rounded ends.

Polygon uses a local meter-space Vertices array for one simple contour. Either
winding is accepted, with 3-256 vertices and no holes or repeated closing vertex.
Concave contours split into convex pieces while preserving empty regions; they
share one Body and Collider identity. Edge uses exactly two vertices and collides
on both sides. Chain uses 2-257 open vertices or 3-256 when Loop is enabled. Its
front points right along the contour, with neighboring ghost vertices suppressing
internal-edge contacts. Chain requires a static, non-trigger body. Mirroring a
chain component preserves its authored front side.

Invalid self-intersections, repeated/too-close vertices, unsafe numeric values or
unsupported changes report LastError and retain the complete previous group.
Contour/ghost spacing starts at 0.01 meters. Queries return each actual piece and
its `QueryHit2D.subShapeId`; the builders number parts from one per geometry
revision. `GetShapeHandles()` exposes all members and `IsQueryReady()` validates
them. Vertices and Loop save and clone as configuration. Automated tests cover
real mass/impulse, concave queries, one-sided collision, seam sliding, transformed
children and full-group lifetime. Polygon drawing tools, Composite/hole component
authoring, Tilemap content integration and visible Inspector acceptance remain pending.

A Rigidbody collects colliders from its object and descendants up to another Rigidbody. Standalone colliders create static bodies. One object cannot be driven by both 2D and 3D rigidbodies. The 2D solver writes XY position and Z rotation while retaining Z position. The 2D content module owns PPU conversion from sprite pixels to world units.

Edit mode synchronizes query geometry without simulating. Play uses independent scene worlds; physics owns dynamic pose and moving a parent does not teleport its dynamic child. Tilt, degenerate transforms and shear produce component diagnostics. Native and scene lifecycle tests passed on Windows Debug; visible editor interaction remains unverified.

Scene physics settings now save and clone gravity in both dimensions, Box2D solver subdivisions, worker counts and optional render interpolation. Existing scenes without settings retain the default values. The native `Scene::SetPhysicsSettings` API applies gravity and subdivisions to current worlds; worker changes take effect when a world is recreated. A dedicated editor settings control remains pending.

With `interpolate=true` (default off), rendering samples the last two fixed poses without changing authoritative Transforms or queries. Mesh/light/skybox proxies, Sprites, particle view transforms and game cameras use this presentation path. Visual children inherit their nearest active body's presentation pose; nested bodies remain independent. Teleport, restore, shape rebuild, pause and single Step clear history. Visible smooth-motion and GPU acceptance are tracked separately from automated proxy/camera tests.

## Native query API

`PhysicsWorld` retains the old registration APIs and adds CreateBody plus separate Attach APIs for boxes, spheres, capsules, SDK custom cylinders, convex meshes, static triangle meshes and sampled heightfields. Dynamic concave meshes are rejected. Heightfield input is row-major meter data along X/Z, quantized with an automatic 16-bit height scale; this is not a full Terrain authoring tool. Acquire `Read(QueryFilter)` for `Raycast`, `RaycastAll`, `SweepSphere` and `OverlapSphere`. Release read views before mutating the same world on that thread.

Scenes own independent query worlds. [Particle Systems](../audio-vfx/particles.md) connect to their owning scene by default. Collider shape, dimensions, layers, and Trigger settings are reflected/scriptable; general queries remain native APIs rather than a complete C# / Lua physics query library.

3D read views also provide SweepShape, SweepShapeAll, SweepShapeNonAlloc, OverlapShape and OverlapShapeNonAlloc. QueryGeometry3D describes a sphere, box, Y-axis capsule/cylinder or an existing convex shape in the same world. Borrowing a shape avoids cooking and automatically ignores its owning body. GetShapeWorldPose supplies the full pose including native local alignment. Static triangle meshes and heightfields remain targets and explicitly return UnsupportedGeometry as source volumes. Status distinguishes a valid miss, invalid input and invalid handles. Buffers report count, total and truncated; an empty buffer counts capacity. Primitive sweeps default to the SDK precise path, while convex meshes and cylinders retain SDK GJK tolerance. initialOverlap marks a sweep starting inside geometry; check hasPointAndNormal before using contact position/normal.

`PhysicsWorld2D` provides safe body/shape handles, compound bodies, mass/density, force modes, CCD, motion locks, sleeping, Raycast, RaycastAll, CircleCast and OverlapCircle. Native angles and angular velocities use radians. Overlaps return identity; check `QueryHit2D.hasPointAndNormal` before reading contact geometry.

2D read views also provide SweepShape/SweepShapeAll/SweepShapeNonAlloc and
OverlapShape/OverlapShapeNonAlloc for circles, boxes, Y-axis capsules, validated
convex outlines and existing solid shape templates. GetShapeWorldPose supplies
the template's committed pose, including its local offset/frame. The source body
and sibling colliders are excluded automatically. Edge/Chain can be targets but
return UnsupportedGeometry as source volumes. Invalid and stale input is checked
before entering the backend query.

The new ShapeQueryHit2D carries initialOverlap and geometry-validity flags without
changing the legacy result layout. Initial-contact sweeps return zero distance
and unavailable point/normal; includeInitialOverlaps=false omits them. Caller
buffers report count, total and truncated and retain nearest hits; an empty buffer
counts capacity. Geometric radians, meter units and SDK contact tolerances apply.
PhysicsQueries2D C++ helpers query one actual Collider part through a retained
read view. They use current committed physics without synchronizing or stepping.
Full C#/Lua buffered query bindings remain separate work. The character movement
layer uses the same native geometry and filtering.

Both dimensions offer `BeginMutationBatch()` so queries cannot observe a partially rebuilt collider set. Release ReadAccess on the same thread before mutation.
Native `PhysicsCommandBuffer` records body creation, shape attachment/replacement, dynamics settings and release for a later FIFO commit. The queue owns geometry input, and result tickets validate buffer identity and generation. Component creation/removal and motion commands issued during contact callbacks wait for a safe boundary; `Scene::TrySyncTransforms()` returns false within that callback scope. Callbacks may keep their query views open; direct native mutation still requires releasing those views. Stop clears unconsumed motion commands and releases objects in retained old worlds.
Native world gravity and Box2D subdivisions follow the same commit boundary. Calling `Scene::Stop()` in a callback queues a stop; safe synchronization then stops the scene and cancels remaining catch-up ticks. SceneManager refuses immediate loading, unloading or sandbox discard in that callback. Use `LoadAndPlayDelayed` and run `Update()` after the callback returns. Automated checks cover Prefab object-graph instances in both dimensions, collider reparenting, independent nested dynamic poses and repeated replacement of saved runtime scenes. Complete Prefab asset workflows and mouse-driven editor acceptance remain separate.
Both also offer RaycastNonAlloc and overlap NonAlloc methods with caller-owned arrays. Results report written count, total hits and truncated. Ray buffers keep the nearest hits; an empty array counts required capacity. Both native worlds can capture/restore state for unchanged world, shape topology and dynamics configuration. This excludes solver caches and strict cross-platform deterministic replay.

Both dimensions aggregate compound contacts and Triggers by Collider owner pair,
with Enter, at most one Stay per step, and Exit. Sleeping contacts retain Stay.
Events carry step index and representative part identities. Active 3D contacts
have up to four real samples; 2D contacts have up to two, with separate contact
and impulse validity flags. Trigger, sleeping and Exit data can be unavailable.
2D impulses are the native last solver sample, not a whole-step sum. Both worlds
also expose dynamic sleep/wake transitions at step end. Engine C++ dispatch runs
after pose writeback, rechecks identities before each listener, supports listener
removal/object deletion and stops when Stop is pending. Complete C#/Lua event
data bindings remain pending.

ScenePhysicsCollision.h provides independent 32-layer simulation matrices through
GetSceneCollisionSettings/SetSceneCollisionSettings. They default to all enabled,
save/clone with the scene, and update the native worlds at safe synchronization.
CollisionLayerMatrix::Set takes two layer indices (0..31) and updates both
directions. Shape Layers/Collision Mask still apply. IgnoreSceneCollision queues
temporary body-pair suppression for one dimension, including compound shapes and
Triggers; those pairs clear on Stop and never save native handles. Query filters
retain their existing meaning, so simulation suppression does not hide geometry
from ray/shape queries. Dedicated matrix Inspector controls and visible acceptance
remain pending.

## Physics resources and offline cooking

`.physmat` materials and `.collisionmesh` resources use existing `.meta` GUIDs, PPtr references, ArtifactDB, native artifact containers and runtime manifests. Shared Cook and editor import/reimport call the same compiler. Both collider dimensions expose `physicsMaterial`; 3D additionally exposes `collisionMesh` and the `COLLISION_MESH` shape value. Colliders without resources retain their inline properties.

Sources are JSON version 1. Materials configure `staticFriction`, `dynamicFriction`, `restitution`, `friction2D` and `restitution2D` independently. The average/minimum/multiply/maximum `frictionCombine` and `restitutionCombine` modes apply to 3D; 2D retains Box2D mixing. The minimal material is `{"version":1}`.

Legacy physics material values and `AssetDefinition` sources share the same
reflected definition and validation. Compilation and the source hash use the same
captured bytes.

Collision sources support `kind: "convex"` point clouds, `"triangle"` vertices/indices and `"heightfield"` sampled meter grids. Optional `bakeScale`, welding parameters and convex vertex limit affect cooking. Mirrored meshes have their triangle winding corrected during Cook; heightfields require positive scale. Runtime loads cooked streams and shares native geometry across worlds using the same resource. Triangle meshes/heightfields remain static and non-trigger, while convex meshes support dynamic simulation. Mesh Transform mirrors require baking. Invalid data and unsupported transforms report diagnostics while retaining the previous valid shape.

Legacy `.collisionmesh` values and `AssetDefinition` sources share one reflected
definition and Cook path. Generated reflection describes the kind, scale, welding
and heightfield spacing settings; physics asset code handles bulk vertices, indices
and height samples. A dedicated editor for bulk geometry is not yet available.

Cache inputs include source GUID/content, baking parameters, metadata, backend version and target. Cancellation or stale source data retains the last valid artifact. Native collision Cook requires a matching host OS/CPU and explicitly rejects cross-platform/architecture requests; platform acceptance remains separate. Loaders verify SHA-256, type, GUID/fileID, version and runtime target. Scenes save references only.

Automated gates cover actual heightfield support, both-dimension material rebound, cache invalidation, resource reload and scene cloning. A runtime-manifest test deletes source/meta files and removes ArtifactDB before loading and simulating cooked collision. Dedicated authoring UI, drag/drop, Undo/Redo, visible interaction and complete Player Cook acceptance remain pending.

## Reusable compound Shapes

`.physshape` groups 1-256 primitive or cooked-mesh parts under one Collider.
Select Shape Asset (value 5) and assign its typed Shape Resource reference.
The JSON source uses version 1, with positive, unique part IDs:

```json
{"version":1,"shapes":[
  {"id":7,"type":"box","halfExtents":[1,0.25,0.5],"position":[-2,0,0]},
  {"id":19,"type":"sphere","radius":0.5,"position":[2,0,0]}
]}
```

Both the legacy value format above and sources with an `AssetDefinition` envelope
use the same reflected definition. The shared edit session saves an
`AssetDefinition`; legacy values remain valid for import and Cook. Ordinary part
fields and mesh/material references use reflection for serialization and dependency
collection, while geometry conversion and physics construction remain specialized.
The edit session has automated coverage; Asset Browser / Inspector integration and
interactive acceptance are still pending.

Types are box, sphere, capsule, cylinder and mesh. Optional rotation is an
X/Y/Z/W quaternion; scale and position use the Collider's local meter frame.
Mesh parts specify `"mesh":{"guid":"..."}` for a `.collisionmesh` resource.
Any part can override its material with `"material":{"guid":"..."}` for
`.physmat`. All parts use the Collider's layer, mask and Trigger. Spheres require
uniform scale and capsules/cylinders equal radial X/Z scale; shear and unbaked
mesh reflection produce diagnostics. Triangle/heightfield parts remain static
and non-trigger.

Import, Cook and runtime manifests follow the existing asset pipeline, including
transitive mesh/material dependencies. Reload replaces the entire group at safe
synchronization while preserving its Body. Invalid geometry or unresolved children
retain the previous group. Native queries return `subShapeId`; contact events
identify a representative pair with `firstSubShapeId` and `secondSubShapeId`.
Part IDs survive source reordering; successful replacement invalidates old native
shape handles. Ordinary body rotation preserves the group. Resource authoring UI,
drag/drop, Undo/Redo and visible editor acceptance remain pending.

## Composite and Tilemap collision input

The native `BuildComposite2D` API unions multiple polygons with explicit holes.
It preserves empty regions and avoids overlapping mass. Source rings accept
either winding; invalid or touching/nested holes reject. Geometry uses a 0.1 mm
baking grid and the existing 0.01-meter contour tolerance. The result consists
of validated convex parts, with canonical IDs for the generated revision.

`TilemapCollision2D` now accepts stable source GUIDs and immutable chunk revisions,
cell sizes in meters, per-cell contours/transforms, resolved material identity and
physical/filter properties. Compatible adjacent cells merge across loaded chunk
boundaries. Dirty and deleted chunks invalidate old background results; deletion
revisions prevent older data from returning. Capture input, build in a TaskGraph
job and publish at the owning scene's safe synchronization point. Publication
preserves the old complete collision set on failure. The current bounded builder
rebuilds all loaded chunks for a source; local update optimization remains pending.

This physics adapter supports up to 64 loaded chunks, 4096 cells and 4096 output
shapes. It owns one static body and releases it when cleared/destroyed. Content
code must resolve materials and convert pixels to meters before submission.
`oneWay=true` publishes native one-way surfaces. Merge groups include transformed
support direction; Trigger and one-way cannot be combined on a cell.
The current checkout has no Tilemap/TileSet content component. Editor painting,
save/reload, Undo/Redo, scene-component adaptation, scripting and the complete 2D
Platformer remain **Partial** pending actual integration and interactive acceptance.

## Constraints

The reflected entries Physics/Joint and Physics 2D/Joint use the owning object's
or nearest active ancestor's same-dimension Rigidbody. 3D supports Fixed, Hinge,
Distance, Slider, Point, Cone/Twist, Six DOF and Spring. 2D supports Distance,
Revolute, Prismatic, Weld, Motor, Wheel, Drag and Rope. These use the native SDK
solvers. Limits, motors, spring settings and break thresholds are configuration;
native joint handles are never saved.

After rebuilding Editor, add a Joint beside a Rigidbody. Use World Anchor is on
by default. To link bodies, turn it off and assign Connected Body. This explicit
choice keeps a missing reference from becoming a world attachment after reload.
Anchors use local meters in the owning body frame, not sprite pixels or child
render scale. Angles use radians; 3D frame rotations are quaternions. Hinge rotates
around frame X; Slider/Prismatic move along it. D6 drives independently control
translation, twist, both swing axes or SLERP. SLERP needs unlocked angular axes
and excludes swing/twist drives.

Drag uses Box2D 3.2 Motor Joint position springs with free rotation. Rope has slack
until its maximum length, with a native 0.005-meter minimum. Settings update at
safe scene sync. Same-type edits preserve joint handles; type/connection changes
replace them. Disabling, deleting and stopping release constraints safely.
Breaking reports once, enables collision again when no other joint blocks it,
and stays broken until explicit Repair or another enable/Play lifecycle.

Native GetJointState exposes reaction validity and committed anchors. Sleeping,
new and restored joints have no fresh reaction sample. C++ scene break listeners
use GetPhysicsEvents(scene).jointBreaks3D/2D after pose writeback, with identity
and Stop guards. Full C#/Lua event facades, dedicated joint Gizmos/layouts,
mouse-driven editing/Undo acceptance, Player and other platforms remain separate.

## Character controllers and one-way platforms

Rebuilt metadata registers **Physics/Character Controller** and
**Physics 2D/Character Controller**. Transform position is the capsule foot.
Configure total Height, Radius, contact/step/snap distances, slope degrees,
gravity and speed/push limits, layers/mask and moving-platform inheritance.
The intrinsic solid capsule stays upright in world Y; visual rotation is retained.
Use one enabled character or Rigidbody motion owner per object across dimensions.
Additional solid colliders under a character require a separate nested Rigidbody.

C++ Move sets horizontal velocity in meters/second (XZ in 3D, X in 2D), Jump
queues one grounded jump, and Teleport queues a foot position with optional
velocity preservation. The 2D component adds DropThrough(seconds). Commands run
once at the existing fixed boundary. Native settings/state and real hit events
use safe handles; ScenePhysicsCollision.h exposes characterHits3D/2D after pose
writeback with per-listener identity checks. Full multilingual hit data is pending.

Explicit Transform edits teleport with velocity; parent movement preserves the
character's simulated world pose. Positive scale affects dimensions, 3D X/Z
radial scale must match, and ancestors require uniform scale for pose writeback.
An overlapping expansion retains the previous capsule and reports LastError.
Configuration saves/clones; handles, commands and presentation history do not.
Optional interpolation uses rendering snapshots without changing Transforms.

Collider2D One Way defaults off. Its local normal selects the supported side;
margin uses meters and minimum normal dot rejects opposing faces. Rotation,
scale and reflection transform that direction. Ordinary and continuous contacts
share preprocessing, and active drop wakes/refilters existing contacts. Native
queries remain two-sided. A character can land and jump on ordinary solid ground
while its one-way drop timer is active. Automated runtime/scene checks are Windows evidence;
dedicated Gizmos, Inspector/Undo/preview and actual mouse-driven acceptance,
external Tilemap editing integration and the complete Platformer remain Partial.

## Dependencies and build

CMake pins PhysX 5.6.1 and Box2D 3.2.0 source archives and checksums and requires CMake 3.22 or newer. Offline overrides are `NLS_PHYSX_SOURCE_DIR` (containing `physx/`) and `NLS_BOX2D_SOURCE_DIR` (the Box2D source root). SDK sources and binaries stay in the build directory.

Use `ctest --test-dir Build-tests -C Debug -L physics --output-on-failure` for native, scene and integration checks. Play session tests run in `NullusUnitTests`.
`NullusPhysicsTests` separately exercises the native Physics/Math/Base boundary
without an Engine, renderer or window dependency, including Composite/Tilemap.
They cover both backends, the fixed-step clock, shared TaskGraph, query atomicity, scenes, serialization, and cleanup.

The default interval is 1/60 second, with at most 8 ticks per frame and a 0.25-second debt cap. Box2D solver subdivisions are independent and default to 4. Playback single stepping executes exactly one fixed tick, including at TimeScale zero, and preserves the ordinary fractional remainder. [Animation](../animation/workflow.md) supplies poses and presentation alongside character movement.

## Related pages

- [Lifecycle and Activation](../scene/lifecycle.md) explains fixed-step callbacks.
- [Feature Status Matrix](../roadmap/index.md) separates capabilities from validation.
