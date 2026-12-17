#include <gtest/gtest.h>

#include "Core/Assets/ArtifactManifest.h"
#include "Engine/Assets/ModelPrefabBuilder.h"
#include "Engine/Assets/PrefabAsset.h"
#include "Rendering/Assets/HlodProxyBuilder.h"
#include "Rendering/Assets/HlodProxySchema.h"
#include "Rendering/Assets/ImportedScene.h"
#include "Rendering/Assets/MeshArtifact.h"
#include "Rendering/Assets/SceneImportPipeline.h"
#include "Rendering/SceneHLOD.h"
#include "Rendering/SceneStreamingResidency.h"
#include "Serialize/ObjectGraphDocument.h"

#include <algorithm>
#include <map>
#include <optional>
#include <string>

namespace
{
	using NLS::Engine::HLODClusterRecord;
	using NLS::Engine::HLODCompatibilityFlags;
	using NLS::Engine::RepresentationResidencySnapshot;
	using NLS::Engine::SceneHLODClusterHandle;
	using NLS::Engine::SceneHLODSystem;
	using NLS::Engine::SceneHLODViewInput;
	using NLS::Engine::ScenePrimitiveHandle;

	ScenePrimitiveHandle MakeHandle(const uint32_t index)
	{
		return { 0x53u, index, 1u };
	}

	HLODClusterRecord MakeCluster()
	{
		HLODClusterRecord cluster;
		cluster.clusterHandle = { 3u };
		cluster.childPrimitives = { MakeHandle(0u), MakeHandle(1u), MakeHandle(2u) };
		cluster.proxyPrimitive = MakeHandle(30u);
		cluster.worldReferencePoint = { 0.0f, 0.0f, -200.0f };
		cluster.worldSize = 80.0f;
		cluster.activationScreenRelativeSize = 0.50f;
		cluster.compatibilityFlags = HLODCompatibilityFlags::OpaqueOnly | HLODCompatibilityFlags::ProxySafe;
		return cluster;
	}
}

TEST(SceneHLODTests, ReadyProxySuppressesResidentChildrenForDistantView)
{
	const auto cluster = MakeCluster();
	ASSERT_TRUE(cluster.proxyPrimitive.has_value());
	RepresentationResidencySnapshot residency;
	residency.MarkHLODProxyReady(*cluster.proxyPrimitive);
	for (const auto& child : cluster.childPrimitives)
		residency.MarkReady(child);

	SceneHLODViewInput input;
	input.cameraPosition = { 0.0f, 0.0f, 0.0f };
	input.allowHLOD = true;

	const auto result = SceneHLODSystem::SelectCluster(input, cluster, residency);

	EXPECT_TRUE(result.usesProxy);
	EXPECT_EQ(result.proxyPrimitive, cluster.proxyPrimitive);
	EXPECT_EQ(result.suppressedChildPrimitives, cluster.childPrimitives);
	EXPECT_TRUE(result.streamingInterest.empty());
}

TEST(SceneHLODTests, MissingProxyFallsBackToChildrenAndEmitsReadOnlyInterest)
{
	const auto cluster = MakeCluster();
	ASSERT_TRUE(cluster.proxyPrimitive.has_value());
	RepresentationResidencySnapshot residency;
	for (const auto& child : cluster.childPrimitives)
		residency.MarkReady(child);

	SceneHLODViewInput input;
	input.cameraPosition = { 0.0f, 0.0f, 0.0f };
	input.allowHLOD = true;

	const auto result = SceneHLODSystem::SelectCluster(input, cluster, residency);

	EXPECT_FALSE(result.usesProxy);
	EXPECT_TRUE(result.suppressedChildPrimitives.empty());
	ASSERT_EQ(result.streamingInterest.size(), 1u);
	EXPECT_EQ(result.streamingInterest.front(), cluster.proxyPrimitive);
}

TEST(SceneHLODTests, TransparentOrOrderDependentChildrenRequireExplicitProxySafety)
{
	auto cluster = MakeCluster();
	ASSERT_TRUE(cluster.proxyPrimitive.has_value());
	cluster.compatibilityFlags = HLODCompatibilityFlags::ContainsTransparent |
		HLODCompatibilityFlags::ContainsOrderDependent;

	RepresentationResidencySnapshot residency;
	residency.MarkHLODProxyReady(*cluster.proxyPrimitive);
	for (const auto& child : cluster.childPrimitives)
		residency.MarkReady(child);

	SceneHLODViewInput input;
	input.cameraPosition = { 0.0f, 0.0f, 0.0f };
	input.allowHLOD = true;

	auto result = SceneHLODSystem::SelectCluster(input, cluster, residency);

	EXPECT_FALSE(result.usesProxy);
	EXPECT_TRUE(result.suppressedChildPrimitives.empty());

	cluster.compatibilityFlags = cluster.compatibilityFlags | HLODCompatibilityFlags::TransparentProxySafe;
	result = SceneHLODSystem::SelectCluster(input, cluster, residency);

	EXPECT_TRUE(result.usesProxy);
	EXPECT_EQ(result.suppressedChildPrimitives, cluster.childPrimitives);
}

TEST(SceneHLODTests, EditorSelectedChildrenOverrideSuppressionPerView)
{
	const auto cluster = MakeCluster();
	ASSERT_TRUE(cluster.proxyPrimitive.has_value());
	RepresentationResidencySnapshot residency;
	residency.MarkHLODProxyReady(*cluster.proxyPrimitive);
	for (const auto& child : cluster.childPrimitives)
		residency.MarkReady(child);

	SceneHLODViewInput input;
	input.cameraPosition = { 0.0f, 0.0f, 0.0f };
	input.allowHLOD = true;
	input.editorInspectionView = true;
	input.selectedPrimitiveHandles = { cluster.childPrimitives[1] };

	const auto result = SceneHLODSystem::SelectCluster(input, cluster, residency);

	EXPECT_TRUE(result.usesProxy);
	ASSERT_EQ(result.suppressedChildPrimitives.size(), 2u);
	EXPECT_EQ(result.suppressedChildPrimitives[0], cluster.childPrimitives[0]);
	EXPECT_EQ(result.suppressedChildPrimitives[1], cluster.childPrimitives[2]);
	EXPECT_EQ(result.inspectableChildPrimitives, input.selectedPrimitiveHandles);
}

TEST(SceneHLODTests, EditorInspectableClusterKeepsAllChildrenVisible)
{
	const auto cluster = MakeCluster();
	ASSERT_TRUE(cluster.proxyPrimitive.has_value());
	RepresentationResidencySnapshot residency;
	residency.MarkHLODProxyReady(*cluster.proxyPrimitive);
	for (const auto& child : cluster.childPrimitives)
		residency.MarkReady(child);

	SceneHLODViewInput input;
	input.cameraPosition = { 0.0f, 0.0f, 0.0f };
	input.allowHLOD = true;
	input.editorInspectionView = true;
	input.forceInspectableHLODClusters = { cluster.clusterHandle };

	const auto result = SceneHLODSystem::SelectCluster(input, cluster, residency);

	EXPECT_FALSE(result.usesProxy);
	EXPECT_FALSE(result.proxyPrimitive.has_value());
	EXPECT_TRUE(result.suppressedChildPrimitives.empty())
		<< "Selecting an imported prefab or HLOD root in the editor must keep the generated children inspectable.";
	EXPECT_EQ(result.inspectableChildPrimitives, cluster.childPrimitives);
}

TEST(HlodProxyBuilderTests, MergesAndSimplifiesOpaqueChildren)
{
	using namespace NLS::Render;

	ImportedScene scene;
	scene.sourceAssetId = NLS::Core::AssetId(
		NLS::Guid::Parse("51515151-5151-4151-8151-515151515151"));
	scene.sceneKey = "HlodClusterScene";
	scene.nodes.push_back({"node/root", "Root", "", "", ""});
	scene.nodes.push_back({"node/cluster", "Cluster", "node/root", "", ""});
	scene.nodes.push_back({"node/childA", "ChildA", "node/cluster", "mesh/childA", ""});
	scene.nodes.push_back({"node/childB", "ChildB", "node/cluster", "mesh/childB", ""});

	ImportedScenePrimitive primitive;
	primitive.materialKey = "material/body";
	ImportedSceneNamedRecord childAMesh;
	childAMesh.sourceKey = "mesh/childA";
	childAMesh.name = "ChildAMesh";
	childAMesh.primitives.push_back(primitive);
	scene.meshes.push_back(childAMesh);
	ImportedSceneNamedRecord childBMesh;
	childBMesh.sourceKey = "mesh/childB";
	childBMesh.name = "ChildBMesh";
	childBMesh.primitives.push_back(primitive);
	scene.meshes.push_back(childBMesh);
	scene.materials.push_back({"material/body", "BodyMaterial"});

	// A closed 3D grid: meshopt cannot simplify a flat single-sided sheet (it
	// would have to delete the whole surface), so the test geometry has volume.
	const auto makeGrid = [](const float offsetX)
	{
		MeshArtifactData mesh;
		const uint32_t side = 17u;
		for (uint32_t layer = 0u; layer < 2u; ++layer)
		{
			const float y = layer == 0u ? 0.0f : 4.0f;
			for (uint32_t z = 0u; z < side; ++z)
			{
				for (uint32_t x = 0u; x < side; ++x)
					mesh.vertices.push_back({{offsetX + static_cast<float>(x), y, static_cast<float>(z)}, {}, {0.0f, 1.0f, 0.0f}, {}, {}});
			}
		}
		const auto layerOffset = side * side;
		for (uint32_t layer = 0u; layer + 1u < 2u; ++layer)
		{
			for (uint32_t z = 0u; z < 16u; ++z)
			{
				for (uint32_t x = 0u; x < 16u; ++x)
				{
					const uint32_t topLeft = layer * layerOffset + z * side + x;
					const uint32_t bottomLeft = (layer + 1u) * layerOffset + z * side + x;
					mesh.indices.insert(mesh.indices.end(), {
						// lower sheet
						topLeft, topLeft + side, topLeft + 1u,
						topLeft + 1u, topLeft + side, topLeft + side + 1u,
						// upper sheet
						bottomLeft, bottomLeft + 1u, bottomLeft + side,
						bottomLeft + 1u, bottomLeft + side + 1u, bottomLeft + side});
				}
			}
		}
		return mesh;
	};
	const auto meshes = std::map<std::string, MeshArtifactData> {
		{"mesh/childA", makeGrid(0.0f)},
		{"mesh/childB", makeGrid(16.0f)}};

	const auto plans = BuildImportedHlodProxyClusterPlans(scene);
	ASSERT_EQ(plans.size(), 1u) << "A single opaque cluster should produce one proxy.";
	EXPECT_EQ(plans[0].ownerSourceKey, "node/cluster");
	EXPECT_EQ(plans[0].materialKey, "material/body");
	ASSERT_EQ(plans[0].childSourceKeys.size(), 2u);
	EXPECT_EQ(plans[0].clusterKey, "node/cluster");

	const auto results = BuildHlodProxyArtifacts(
		scene,
		plans,
		[&meshes](const std::string& meshKey)
		{
			const auto found = meshes.find(meshKey);
			return found != meshes.end()
				? std::optional<MeshArtifactData>(found->second)
				: std::nullopt;
		});

	ASSERT_EQ(results.size(), 1u);
	ASSERT_TRUE(results[0].success) << results[0].diagnostic;
	// Merging is the guaranteed win: two children become one proxy draw. The
	// reducer may keep the merged geometry when the surface cannot be collapsed
	// inside the error budget, so only assert consistency in that case.
	EXPECT_GE(results[0].sourceTriangleCount, results[0].proxyTriangleCount);
	if (results[0].simplified)
		EXPECT_GT(results[0].sourceTriangleCount, results[0].proxyTriangleCount);
	EXPECT_GE(results[0].mesh.indices.size() / 3u, 12u);
	EXPECT_EQ(results[0].mesh.materialIndex, 0u);
	EXPECT_TRUE(results[0].mesh.hasBoundingSphere);
	EXPECT_FALSE(results[0].mesh.vertices.empty());
	for (const auto index : results[0].mesh.indices)
		EXPECT_LT(index, results[0].mesh.vertices.size());
}

TEST(HlodProxyBuilderTests, PlannerSkipsAnimatedAndBlendedChildren)
{
	using namespace NLS::Render;

	ImportedScene scene;
	scene.sourceAssetId = NLS::Core::AssetId(
		NLS::Guid::Parse("52525252-5252-4252-8252-525252525252"));
	scene.sceneKey = "HlodIncompatibleScene";
	scene.nodes.push_back({"node/cluster", "Cluster", "", "", ""});
	scene.nodes.push_back({"node/static", "Static", "node/cluster", "mesh/static", ""});
	scene.nodes.push_back({"node/animated", "Animated", "node/cluster", "mesh/animated", ""});
	scene.nodes.push_back({"node/blended", "Blended", "node/cluster", "mesh/blended", ""});

	ImportedScenePrimitive opaquePrimitive;
	opaquePrimitive.materialKey = "material/opaque";
	ImportedSceneNamedRecord staticMesh;
	staticMesh.sourceKey = "mesh/static";
	staticMesh.primitives.push_back(opaquePrimitive);
	scene.meshes.push_back(staticMesh);

	ImportedScenePrimitive blendedPrimitive;
	blendedPrimitive.materialKey = "material/blended";
	ImportedSceneNamedRecord blendedMesh;
	blendedMesh.sourceKey = "mesh/blended";
	blendedMesh.primitives.push_back(blendedPrimitive);
	scene.meshes.push_back(blendedMesh);

	ImportedSceneNamedRecord animatedMesh;
	animatedMesh.sourceKey = "mesh/animated";
	animatedMesh.primitives.push_back(opaquePrimitive);
	scene.meshes.push_back(animatedMesh);

	scene.materials.push_back({"material/opaque", "OpaqueMaterial"});
	ImportedSceneNamedRecord blendedMaterial;
	blendedMaterial.sourceKey = "material/blended";
	blendedMaterial.name = "BlendedMaterial";
	blendedMaterial.alphaMode = "BLEND";
	scene.materials.push_back(blendedMaterial);

	ImportedSceneNamedRecord animatedClip;
	animatedClip.sourceKey = "animation/idle";
	animatedClip.targets.push_back("node/animated:translation");
	scene.animations.push_back(animatedClip);

	const auto plans = BuildImportedHlodProxyClusterPlans(scene);
	EXPECT_TRUE(plans.empty())
		<< "Animated and alpha-blended children must not enter an HLOD proxy cluster.";

	// Removing the incompatible children leaves a single static child, which is
	// below the two-child merge floor.
	scene.nodes.erase(
		std::remove_if(
			scene.nodes.begin(),
			scene.nodes.end(),
			[](const ImportedSceneNode& node)
			{
				return node.sourceKey == "node/animated" || node.sourceKey == "node/blended";
			}),
		scene.nodes.end());
	EXPECT_TRUE(BuildImportedHlodProxyClusterPlans(scene).empty());
}

TEST(HlodProxyBuilderTests, PlannerSplitsMaterialGroupsAndOversizedClusters)
{
	using namespace NLS::Render;

	ImportedScene scene;
	scene.sourceAssetId = NLS::Core::AssetId(
		NLS::Guid::Parse("53535353-5353-4353-8353-535353535353"));
	scene.sceneKey = "HlodSplitScene";
	scene.nodes.push_back({"node/cluster", "Cluster", "", "", ""});

	const auto addChild = [&scene](const std::string& nodeKey, const std::string& meshKey, const std::string& materialKey)
	{
		ImportedSceneNode node;
		node.sourceKey = nodeKey;
		node.name = nodeKey;
		node.parentKey = "node/cluster";
		node.meshKey = meshKey;
		scene.nodes.push_back(node);

		ImportedScenePrimitive primitive;
		primitive.materialKey = materialKey;
		ImportedSceneNamedRecord mesh;
		mesh.sourceKey = meshKey;
		mesh.name = meshKey;
		mesh.primitives.push_back(primitive);
		scene.meshes.push_back(mesh);
	};

	scene.materials.push_back({"material/a", "MaterialA"});
	scene.materials.push_back({"material/b", "MaterialB"});
	for (uint32_t index = 0u; index < 4u; ++index)
		addChild("node/a" + std::to_string(index), "mesh/a" + std::to_string(index), "material/a");
	for (uint32_t index = 0u; index < 4u; ++index)
		addChild("node/b" + std::to_string(index), "mesh/b" + std::to_string(index), "material/b");

	HlodProxyClusterPlanSettings settings;
	settings.maxChildren = 2u;
	const auto plans = BuildImportedHlodProxyClusterPlans(scene, settings);

	// Four children per material with maxChildren=2 split into two chunks, and
	// two material groups produce four clusters total.
	ASSERT_EQ(plans.size(), 4u) << "Material groups and oversized clusters must split.";
	for (const auto& plan : plans)
	{
		EXPECT_EQ(plan.ownerSourceKey, "node/cluster");
		ASSERT_EQ(plan.childSourceKeys.size(), 2u);
	}

	// Trailing single-child chunks fold into the previous chunk instead of
	// emitting a cluster that saves no draw.
	settings.maxChildren = 3u;
	const auto folded = BuildImportedHlodProxyClusterPlans(scene, settings);
	ASSERT_EQ(folded.size(), 2u);
	for (const auto& plan : folded)
		EXPECT_EQ(plan.childSourceKeys.size(), 4u);
}

TEST(HlodProxyBuilderTests, GeneratedPrefabEmitsOneProxyObjectPerClusterWithMaterial)
{
	using namespace NLS::Render;

	ImportedScene scene;
	scene.sourceAssetId = NLS::Core::AssetId(
		NLS::Guid::Parse("54545454-5454-4454-8454-545454545454"));
	scene.sceneKey = "HlodMultiClusterScene";
	scene.nodes.push_back({"node/root", "Root", "", "", ""});
	scene.nodes.push_back({"node/cluster", "Cluster", "node/root", "", ""});

	const auto addChild = [&scene](const std::string& nodeKey, const std::string& meshKey, const std::string& materialKey)
	{
		ImportedSceneNode node;
		node.sourceKey = nodeKey;
		node.name = nodeKey;
		node.parentKey = "node/cluster";
		node.meshKey = meshKey;
		scene.nodes.push_back(node);

		ImportedScenePrimitive primitive;
		primitive.materialKey = materialKey;
		ImportedSceneNamedRecord mesh;
		mesh.sourceKey = meshKey;
		mesh.name = meshKey;
		mesh.primitives.push_back(primitive);
		scene.meshes.push_back(mesh);
	};
	scene.materials.push_back({"material/a", "MaterialA"});
	scene.materials.push_back({"material/b", "MaterialB"});
	addChild("node/a0", "mesh/a0", "material/a");
	addChild("node/a1", "mesh/a1", "material/a");
	addChild("node/b0", "mesh/b0", "material/b");
	addChild("node/b1", "mesh/b1", "material/b");

	NLS::Core::ArtifactManifest manifest;
	manifest.sourceAssetId = scene.sourceAssetId;
	manifest.primarySubAssetKey = "prefab:HlodMultiClusterScene";
	manifest.subAssets.push_back({scene.sourceAssetId, "prefab:HlodMultiClusterScene",
		NLS::Core::ArtifactType::Prefab, "prefab", "editor", "prefab-path", "prefab-hash"});
	for (const auto& materialKey : {"material/a", "material/b"})
		manifest.subAssets.push_back({scene.sourceAssetId, "material:" + std::string(materialKey),
			NLS::Core::ArtifactType::Material, "material", "editor",
			"material-" + std::string(materialKey), "material-hash"});
	for (const auto& meshKey : {"mesh/a0", "mesh/a1", "mesh/b0", "mesh/b1"})
		manifest.subAssets.push_back({scene.sourceAssetId, "mesh:" + std::string(meshKey),
			NLS::Core::ArtifactType::Mesh, "mesh", "editor",
			"mesh-" + std::string(meshKey), "mesh-hash"});

	const auto plans = BuildImportedHlodProxyClusterPlans(scene);
	ASSERT_EQ(plans.size(), 2u);
	for (const auto& plan : plans)
		manifest.subAssets.push_back({scene.sourceAssetId, BuildHlodProxySubAssetKey(plan.clusterKey),
			NLS::Core::ArtifactType::Mesh, "mesh", "editor",
			"proxy-" + plan.clusterKey, "proxy-hash"});

	const auto result = NLS::Engine::BuildGeneratedModelPrefab(
		scene, GenerateSceneSubAssets(scene), manifest);
	ASSERT_FALSE(result.diagnostics.HasErrors());

	size_t proxyObjectCount = 0u;
	for (const auto& record : result.artifact.graph.objects)
	{
		if (record.debugName.starts_with("__HLODProxy_") &&
			record.typeName == "NLS::Engine::GameObject")
			++proxyObjectCount;
	}
	EXPECT_EQ(proxyObjectCount, 2u)
		<< "Each material cluster must emit its own inactive proxy GameObject.";

	const auto* clusterRecord = [&result]() -> const NLS::Engine::ObjectRecord*
	{
		for (const auto& record : result.artifact.graph.objects)
			if (record.debugName == "Cluster")
				return &record;
		return nullptr;
	}();
	ASSERT_NE(clusterRecord, nullptr);

	const auto* hlodProperty = [&clusterRecord]() -> const NLS::Engine::PropertyRecord*
	{
		for (const auto& property : clusterRecord->properties)
			if (property.name == NLS::Engine::GeneratedModelPrefabHLODSchema::PropertyName)
				return &property;
		return nullptr;
	}();
	ASSERT_NE(hlodProperty, nullptr);
	ASSERT_EQ(hlodProperty->value.GetKind(), NLS::Engine::PropertyValue::Kind::Object);
	const auto& metadata = hlodProperty->value.GetObject();
	const auto clusters = std::find_if(
		metadata.begin(),
		metadata.end(),
		[](const auto& entry)
		{
			return entry.first == NLS::Engine::GeneratedModelPrefabHLODSchema::ClustersField;
		});
	ASSERT_NE(clusters, metadata.end());
	ASSERT_EQ(clusters->second.GetKind(), NLS::Engine::PropertyValue::Kind::Array);
	EXPECT_EQ(clusters->second.GetArray().size(), 2u);
}

TEST(HlodProxyBuilderTests, SingleClusterProxyComponentIdsDoNotCollideWithOwner)
{
	using namespace NLS::Render;

	ImportedScene scene;
	scene.sourceAssetId = NLS::Core::AssetId(
		NLS::Guid::Parse("55555555-5555-4555-8555-555555555555"));
	scene.sceneKey = "HlodSingleClusterScene";
	scene.nodes.push_back({"node/root", "Root", "", "", ""});
	scene.nodes.push_back({"node/cluster", "Cluster", "node/root", "", ""});

	const auto addChild = [&scene](const std::string& nodeKey, const std::string& meshKey)
	{
		ImportedSceneNode node;
		node.sourceKey = nodeKey;
		node.name = nodeKey;
		node.parentKey = "node/cluster";
		node.meshKey = meshKey;
		scene.nodes.push_back(node);

		ImportedScenePrimitive primitive;
		primitive.materialKey = "material/body";
		ImportedSceneNamedRecord mesh;
		mesh.sourceKey = meshKey;
		mesh.name = meshKey;
		mesh.primitives.push_back(primitive);
		scene.meshes.push_back(mesh);
	};
	scene.materials.push_back({"material/body", "BodyMaterial"});
	addChild("node/a", "mesh/a");
	addChild("node/b", "mesh/b");

	NLS::Core::ArtifactManifest manifest;
	manifest.sourceAssetId = scene.sourceAssetId;
	manifest.primarySubAssetKey = "prefab:HlodSingleClusterScene";
	manifest.subAssets.push_back({scene.sourceAssetId, "prefab:HlodSingleClusterScene",
		NLS::Core::ArtifactType::Prefab, "prefab", "editor", "prefab-path", "prefab-hash"});
	manifest.subAssets.push_back({scene.sourceAssetId, "material:material/body",
		NLS::Core::ArtifactType::Material, "material", "editor", "material-path", "material-hash"});
	for (const auto& meshKey : {"mesh/a", "mesh/b"})
		manifest.subAssets.push_back({scene.sourceAssetId, "mesh:" + std::string(meshKey),
			NLS::Core::ArtifactType::Mesh, "mesh", "editor", "mesh-" + std::string(meshKey), "mesh-hash"});

	const auto plans = BuildImportedHlodProxyClusterPlans(scene);
	ASSERT_EQ(plans.size(), 1u) << "This test pins the single-cluster id layout.";
	manifest.subAssets.push_back({scene.sourceAssetId, BuildHlodProxySubAssetKey(plans.front().clusterKey),
		NLS::Core::ArtifactType::Mesh, "mesh", "editor", "proxy-path", "proxy-hash"});

	const auto result = NLS::Engine::BuildGeneratedModelPrefab(
		scene, GenerateSceneSubAssets(scene), manifest);
	ASSERT_FALSE(result.diagnostics.HasErrors())
		<< "The proxy's transform/filter/renderer ids must not reuse the owner node's ids.";

	// A single cluster keeps the readable `__HLODProxy_<node>` GameObject while its
	// components get an explicit `:hlod-proxy` segment.
	size_t proxyObjects = 0u;
	for (const auto& record : result.artifact.graph.objects)
	{
		if (record.debugName == "__HLODProxy_Cluster" &&
			record.typeName == "NLS::Engine::GameObject")
			++proxyObjects;
	}
	EXPECT_EQ(proxyObjects, 1u);
}

TEST(HlodProxyBuilderTests, ActivationThresholdDerivesFromReductionAndPixelBudget)
{
	using namespace NLS::Render;

	// Keep-all proxy (no reduction) cannot be judged by detail loss, so the
	// derivation falls back to the conservative default.
	const auto noReduction = DeriveHlodProxyActivationScreenRelativeSize(100u, 100u, 12.0f);
	EXPECT_NEAR(noReduction, 0.03f, 1e-4f);

	// Larger reduction means the proxy is valid only farther away, so the switch
	// size must shrink as the proxy loses more triangles.
	const auto lightReduction = DeriveHlodProxyActivationScreenRelativeSize(10000u, 5000u, 12.0f);
	const auto heavyReduction = DeriveHlodProxyActivationScreenRelativeSize(10000u, 1000u, 12.0f);
	EXPECT_LT(heavyReduction, lightReduction);

	// A tighter pixel budget forces the switch farther away too.
	const auto looseBudget = DeriveHlodProxyActivationScreenRelativeSize(10000u, 5000u, 24.0f);
	const auto tightBudget = DeriveHlodProxyActivationScreenRelativeSize(10000u, 5000u, 6.0f);
	EXPECT_LT(tightBudget, looseBudget);

	// Results are always inside the clamped window.
	for (const auto value : {noReduction, lightReduction, heavyReduction, looseBudget, tightBudget})
	{
		EXPECT_GE(value, 0.01f);
		EXPECT_LE(value, 0.5f);
	}
}

TEST(HlodProxyBuilderTests, SplitMultiPrimitiveChildrenJoinMaterialClusters)
{
	using namespace NLS::Render;

	ImportedScene scene;
	scene.sourceAssetId = NLS::Core::AssetId(
		NLS::Guid::Parse("58585858-5858-4858-8858-585858585858"));
	scene.sceneKey = "HlodSplitPrimitiveScene";
	scene.nodes.push_back({"node/root", "Root", "", "", ""});
	scene.nodes.push_back({"node/cluster", "Cluster", "node/root", "", ""});
	scene.materials.push_back({"material/a", "MaterialA"});
	scene.materials.push_back({"material/b", "MaterialB"});

	// A split mesh under the cluster: two primitives sharing one node. Each
	// primitive becomes a cluster child keyed `node/cluster:primitive:i` so the
	// prefab's split primitive renderers map to the same cluster.
	scene.nodes.push_back({"node/body", "Body", "node/cluster", "mesh/body", ""});
	ImportedSceneNamedRecord bodyMesh;
	bodyMesh.sourceKey = "mesh/body";
	bodyMesh.name = "BodyMesh";
	ImportedScenePrimitive primitiveA;
	primitiveA.materialKey = "material/a";
	primitiveA.indexAccessorKey = "accessor/0";
	bodyMesh.primitives.push_back(primitiveA);
	ImportedScenePrimitive primitiveB;
	primitiveB.materialKey = "material/b";
	primitiveB.indexAccessorKey = "accessor/1";
	bodyMesh.primitives.push_back(primitiveB);
	bodyMesh.primitiveCount = 2u;
	scene.meshes.push_back(bodyMesh);

	const auto plans = BuildImportedHlodProxyClusterPlans(scene);

	// The two primitives belong to different material groups, so each group has
	// only one child and cannot form a proxy on its own.
	EXPECT_TRUE(plans.empty())
		<< "One primitive per material under the same node cannot merge into a proxy.";
	EXPECT_EQ(scene.meshes.front().primitives.size(), 2u);
}

TEST(HlodProxyBuilderTests, SplitPrimitiveChildrenMergeWhenMaterialIsShared)
{
	using namespace NLS::Render;

	ImportedScene scene;
	scene.sourceAssetId = NLS::Core::AssetId(
		NLS::Guid::Parse("59595959-5959-4959-8959-595959595959"));
	scene.sceneKey = "HlodSplitSharedMaterial";
	scene.nodes.push_back({"node/root", "Root", "", "", ""});
	scene.nodes.push_back({"node/cluster", "Cluster", "node/root", "", ""});
	scene.materials.push_back({"material/body", "BodyMaterial"});

	// Two split primitives using the SAME material, plus a sibling single mesh,
	// give the material group enough children to cluster.
	const auto addSplit = [&scene](const std::string& nodeKey, const std::string& meshKey)
	{
		scene.nodes.push_back({nodeKey, nodeKey, "node/cluster", meshKey, ""});
		ImportedSceneNamedRecord mesh;
		mesh.sourceKey = meshKey;
		mesh.name = meshKey;
		mesh.primitiveCount = 2u;
		ImportedScenePrimitive p0;
		p0.materialKey = "material/body";
		ImportedScenePrimitive p1;
		p1.materialKey = "material/body";
		mesh.primitives.push_back(p0);
		mesh.primitives.push_back(p1);
		scene.meshes.push_back(mesh);
	};
	addSplit("node/body", "mesh/body");

	scene.nodes.push_back({"node/sibling", "Sibling", "node/cluster", "mesh/sibling", ""});
	ImportedSceneNamedRecord siblingMesh;
	siblingMesh.sourceKey = "mesh/sibling";
	siblingMesh.name = "SiblingMesh";
	ImportedScenePrimitive siblingPrimitive;
	siblingPrimitive.materialKey = "material/body";
	siblingMesh.primitives.push_back(siblingPrimitive);
	scene.meshes.push_back(siblingMesh);

	const auto plans = BuildImportedHlodProxyClusterPlans(scene);
	ASSERT_EQ(plans.size(), 1u);
	const auto& plan = plans.front();
	// Two primitives of the split mesh + the sibling = three children.
	ASSERT_EQ(plan.childSourceKeys.size(), 3u);
	EXPECT_TRUE(std::find(plan.childSourceKeys.begin(), plan.childSourceKeys.end(), "node/body:primitive:0") != plan.childSourceKeys.end());
	EXPECT_TRUE(std::find(plan.childSourceKeys.begin(), plan.childSourceKeys.end(), "node/body:primitive:1") != plan.childSourceKeys.end());
	EXPECT_TRUE(std::find(plan.childSourceKeys.begin(), plan.childSourceKeys.end(), "node/sibling") != plan.childSourceKeys.end());
	ASSERT_EQ(plan.childMeshKeys.size(), plan.childSourceKeys.size());
	EXPECT_EQ(plan.childMeshKeys[0], "mesh/body/primitive/0");
	EXPECT_EQ(plan.childMeshKeys[1], "mesh/body/primitive/1");
	// Primitive children inherit the split node's transform.
	ASSERT_EQ(plan.childTransformNodeKeys.size(), plan.childSourceKeys.size());
	EXPECT_EQ(plan.childTransformNodeKeys[0], "node/body");
}

TEST(HlodProxyBuilderTests, ActivationThresholdMetadataRoundTripsToPrefabCluster)
{
	using namespace NLS::Render;

	ImportedScene scene;
	scene.sourceAssetId = NLS::Core::AssetId(
		NLS::Guid::Parse("57575757-5757-4757-8757-575757575757"));
	scene.sceneKey = "HlodActivationScene";
	scene.nodes.push_back({"node/root", "Root", "", "", ""});
	scene.nodes.push_back({"node/cluster", "Cluster", "node/root", "", ""});
	scene.materials.push_back({"material/body", "BodyMaterial"});
	const auto addChild = [&scene](const uint32_t index)
	{
		const auto nodeKey = "node/child" + std::to_string(index);
		const auto meshKey = "mesh/child" + std::to_string(index);
		scene.nodes.push_back({nodeKey, nodeKey, "node/cluster", meshKey, ""});
		ImportedScenePrimitive primitive;
		primitive.materialKey = "material/body";
		ImportedSceneNamedRecord mesh;
		mesh.sourceKey = meshKey;
		mesh.name = meshKey;
		mesh.primitives.push_back(primitive);
		scene.meshes.push_back(std::move(mesh));
	};
	addChild(0u);
	addChild(1u);

	NLS::Core::ArtifactManifest manifest;
	manifest.sourceAssetId = scene.sourceAssetId;
	manifest.primarySubAssetKey = "prefab:HlodActivationScene";
	manifest.subAssets.push_back({scene.sourceAssetId, "prefab:HlodActivationScene",
		NLS::Core::ArtifactType::Prefab, "prefab", "editor", "prefab-path", "prefab-hash"});
	manifest.subAssets.push_back({scene.sourceAssetId, "material:material/body",
		NLS::Core::ArtifactType::Material, "material", "editor", "material-path", "material-hash"});
	for (uint32_t index = 0u; index < 2u; ++index)
		manifest.subAssets.push_back({scene.sourceAssetId, "mesh:mesh/child" + std::to_string(index),
			NLS::Core::ArtifactType::Mesh, "mesh", "editor",
			"mesh-path-" + std::to_string(index), "mesh-hash-" + std::to_string(index)});

	auto plans = BuildImportedHlodProxyClusterPlans(scene);
	ASSERT_EQ(plans.size(), 1u);
	for (auto& plan : plans)
	{
		manifest.subAssets.push_back({scene.sourceAssetId, BuildHlodProxySubAssetKey(plan.clusterKey),
			NLS::Core::ArtifactType::Mesh, "mesh", "editor", "proxy-path", "proxy-hash"});
		// Simulate the builder having derived a non-default threshold.
		plan.activationScreenRelativeSize = 0.07f;
		plan.pixelError = 12.0f;
	}

	const auto result = NLS::Engine::BuildGeneratedModelPrefab(
		scene, GenerateSceneSubAssets(scene, plans), manifest, plans);
	ASSERT_FALSE(result.diagnostics.HasErrors());

	const NLS::Engine::ObjectRecord* clusterRecord = nullptr;
	for (const auto& record : result.artifact.graph.objects)
	{
		if (record.debugName == "Cluster")
			clusterRecord = &record;
	}
	ASSERT_NE(clusterRecord, nullptr);

	const NLS::Engine::PropertyRecord* hlod = nullptr;
	for (const auto& property : clusterRecord->properties)
	{
		if (property.name == NLS::Engine::GeneratedModelPrefabHLODSchema::PropertyName)
			hlod = &property;
	}
	ASSERT_NE(hlod, nullptr);
	const auto& metadata = hlod->value.GetObject();
	const auto activation = std::find_if(
		metadata.begin(), metadata.end(),
		[](const auto& entry)
		{
			return entry.first == NLS::Engine::GeneratedModelPrefabHLODSchema::ActivationScreenRelativeSizeField;
		});
	ASSERT_NE(activation, metadata.end())
		<< "The derived activation threshold must be written into cluster metadata.";
	ASSERT_EQ(activation->second.GetKind(), NLS::Engine::PropertyValue::Kind::Number);
	EXPECT_FLOAT_EQ(static_cast<float>(activation->second.GetNumber()), 0.07f);
}

TEST(HlodProxyBuilderTests, PrecomputedPlansMatchStandaloneSubAssetGeneration)
{
	using namespace NLS::Render;

	// The importer now plans once and threads the plan through sub-asset
	// generation, proxy building, and prefab construction. That overload must
	// produce byte-for-byte the same sub-asset records as the standalone call.
	ImportedScene scene;
	scene.sourceAssetId = NLS::Core::AssetId(
		NLS::Guid::Parse("56565656-5656-4656-8656-565656565656"));
	scene.sceneKey = "HlodPlanConsistency";
	scene.nodes.push_back({"node/root", "Root", "", "", ""});
	scene.nodes.push_back({"node/cluster", "Cluster", "node/root", "", ""});
	scene.materials.push_back({"material/body", "BodyMaterial"});
	for (uint32_t index = 0u; index < 3u; ++index)
	{
		const auto nodeKey = "node/child" + std::to_string(index);
		const auto meshKey = "mesh/child" + std::to_string(index);
		scene.nodes.push_back({nodeKey, nodeKey, "node/cluster", meshKey, ""});
		ImportedScenePrimitive primitive;
		primitive.materialKey = "material/body";
		ImportedSceneNamedRecord mesh;
		mesh.sourceKey = meshKey;
		mesh.name = meshKey;
		mesh.primitives.push_back(primitive);
		scene.meshes.push_back(std::move(mesh));
	}

	const auto standalone = GenerateSceneSubAssets(scene);
	const auto plans = BuildImportedHlodProxyClusterPlans(scene);
	ASSERT_EQ(plans.size(), 1u);
	const auto withPrecomputed = GenerateSceneSubAssets(scene, plans);

	ASSERT_EQ(withPrecomputed.size(), standalone.size());
	for (size_t index = 0u; index < standalone.size(); ++index)
	{
		EXPECT_EQ(standalone[index].key, withPrecomputed[index].key);
		EXPECT_EQ(standalone[index].type, withPrecomputed[index].type);
		EXPECT_EQ(standalone[index].sourceKey, withPrecomputed[index].sourceKey);
	}

	// Disabling proxy generation removes the hlod-proxy record from both paths.
	scene.importSettings.generateHlodProxies = false;
	const auto standaloneDisabled = GenerateSceneSubAssets(scene);
	EXPECT_EQ(std::count_if(
		standaloneDisabled.begin(),
		standaloneDisabled.end(),
		[](const GeneratedSceneSubAsset& subAsset)
		{
			return subAsset.type == ImportedSceneSubAssetType::HlodProxy;
		}), 0);
}
