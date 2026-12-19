#include <gtest/gtest.h>

#include "ModelImport/FbxSdkParser.h"

#ifndef NLS_HAS_AUTODESK_FBX_SDK
#define NLS_HAS_AUTODESK_FBX_SDK 0
#endif

#ifndef NLS_ASSIMP_TEST_MODELS
#define NLS_ASSIMP_TEST_MODELS ""
#endif

#if NLS_HAS_AUTODESK_FBX_SDK
#include <fbxsdk.h>
#endif

#include <algorithm>
#include <array>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <limits>
#include <memory>
#include <numeric>
#include <string>
#include <vector>

namespace
{
#if NLS_HAS_AUTODESK_FBX_SDK
struct FbxSdkObjectDeleter
{
    template<typename T>
    void operator()(T* object) const
    {
        if (object)
            object->Destroy();
    }
};

template<typename T>
using FbxPtr = std::unique_ptr<T, FbxSdkObjectDeleter>;
#endif

float MaxAbsVertexPosition(const std::vector<NLS::Render::ParsedMeshData>& meshes)
{
    float maxPosition = 0.0f;
    for (const auto& mesh : meshes)
    {
        for (const auto& vertex : mesh.vertices)
        {
            maxPosition = std::max(maxPosition, std::fabs(vertex.position[0]));
            maxPosition = std::max(maxPosition, std::fabs(vertex.position[1]));
            maxPosition = std::max(maxPosition, std::fabs(vertex.position[2]));
        }
    }
    return maxPosition;
}

const NLS::Render::ImportedSceneNode* FindNodeByName(
    const NLS::Render::ImportedScene& scene,
    const std::string& name)
{
    const auto found = std::find_if(
        scene.nodes.begin(),
        scene.nodes.end(),
        [&name](const NLS::Render::ImportedSceneNode& node)
        {
            return node.name == name;
        });
    return found != scene.nodes.end() ? &*found : nullptr;
}

#if NLS_HAS_AUTODESK_FBX_SDK
std::filesystem::path MakeFbxSdkImportTestRoot(const char* name)
{
    const auto root = std::filesystem::temp_directory_path() / name;
    std::filesystem::remove_all(root);
    std::filesystem::create_directories(root);
    return root;
}

bool WriteQuadPolygonFbx(const std::filesystem::path& path)
{
    FbxPtr<FbxManager> manager(FbxManager::Create());
    if (!manager)
        return false;

    FbxIOSettings* ioSettings = FbxIOSettings::Create(manager.get(), IOSROOT);
    if (!ioSettings)
        return false;
    manager->SetIOSettings(ioSettings);

    FbxPtr<FbxScene> scene(FbxScene::Create(manager.get(), "QuadPolygonScene"));
    if (!scene)
        return false;

    FbxMesh* mesh = FbxMesh::Create(scene.get(), "QuadPolygonMesh");
    mesh->InitControlPoints(4);
    FbxVector4* controlPoints = mesh->GetControlPoints();
    controlPoints[0] = FbxVector4(0.0, 0.0, 0.0);
    controlPoints[1] = FbxVector4(1.0, 0.0, 0.0);
    controlPoints[2] = FbxVector4(1.0, 1.0, 0.0);
    controlPoints[3] = FbxVector4(0.0, 1.0, 0.0);

    FbxGeometryElementNormal* normals = mesh->CreateElementNormal();
    normals->SetMappingMode(FbxGeometryElement::eByPolygonVertex);
    normals->SetReferenceMode(FbxGeometryElement::eDirect);
    for (int index = 0; index < 4; ++index)
        normals->GetDirectArray().Add(FbxVector4(0.0, 0.0, 1.0));

    FbxGeometryElementUV* uvs = mesh->CreateElementUV("UVSet");
    uvs->SetMappingMode(FbxGeometryElement::eByPolygonVertex);
    uvs->SetReferenceMode(FbxGeometryElement::eIndexToDirect);
    uvs->GetDirectArray().Add(FbxVector2(0.0, 0.0));
    uvs->GetDirectArray().Add(FbxVector2(1.0, 0.0));
    uvs->GetDirectArray().Add(FbxVector2(1.0, 1.0));
    uvs->GetDirectArray().Add(FbxVector2(0.0, 1.0));
    for (int index = 0; index < 4; ++index)
        uvs->GetIndexArray().Add(index);

    FbxSurfacePhong* material = FbxSurfacePhong::Create(scene.get(), "QuadSurface");
    material->Diffuse.Set(FbxDouble3(0.4, 0.5, 0.6));

    FbxLayer* layer = mesh->GetLayer(0);
    if (!layer)
    {
        mesh->CreateLayer();
        layer = mesh->GetLayer(0);
    }

    FbxLayerElementMaterial* materialElement = FbxLayerElementMaterial::Create(mesh, "");
    materialElement->SetMappingMode(FbxLayerElement::eAllSame);
    materialElement->SetReferenceMode(FbxLayerElement::eIndexToDirect);
    materialElement->GetIndexArray().Add(0);
    layer->SetMaterials(materialElement);

    mesh->BeginPolygon(0);
    mesh->AddPolygon(0);
    mesh->AddPolygon(1);
    mesh->AddPolygon(2);
    mesh->AddPolygon(3);
    mesh->EndPolygon();

    FbxNode* node = FbxNode::Create(scene.get(), "QuadPolygonNode");
    node->SetNodeAttribute(mesh);
    node->AddMaterial(material);
    scene->GetRootNode()->AddChild(node);

    FbxPtr<FbxExporter> exporter(FbxExporter::Create(manager.get(), ""));
    if (!exporter || !exporter->Initialize(path.string().c_str(), -1, manager->GetIOSettings()))
        return false;

    return exporter->Export(scene.get());
}

bool ExportScene(FbxManager* manager, FbxScene* scene, const std::filesystem::path& path)
{
    FbxPtr<FbxExporter> exporter(FbxExporter::Create(manager, ""));
    if (!exporter || !exporter->Initialize(path.string().c_str(), -1, manager->GetIOSettings()))
        return false;

    return exporter->Export(scene);
}

bool InitializeFbxScene(
    const char* sceneName,
    FbxPtr<FbxManager>& manager,
    FbxPtr<FbxIOSettings>& ioSettings,
    FbxPtr<FbxScene>& scene)
{
    manager.reset(FbxManager::Create());
    if (!manager)
        return false;

    ioSettings.reset(FbxIOSettings::Create(manager.get(), IOSROOT));
    if (!ioSettings)
        return false;
    manager->SetIOSettings(ioSettings.get());

    scene.reset(FbxScene::Create(manager.get(), sceneName));
    return scene != nullptr;
}

void AddPolygonVertexNormals(FbxMesh* mesh, int count)
{
    FbxGeometryElementNormal* normals = mesh->CreateElementNormal();
    normals->SetMappingMode(FbxGeometryElement::eByPolygonVertex);
    normals->SetReferenceMode(FbxGeometryElement::eDirect);
    for (int index = 0; index < count; ++index)
        normals->GetDirectArray().Add(FbxVector4(0.0, 0.0, 1.0));
}

void AddPolygonVertexUvSet(FbxMesh* mesh, const char* name, const std::vector<FbxVector2>& values)
{
    FbxGeometryElementUV* uvs = mesh->CreateElementUV(name);
    uvs->SetMappingMode(FbxGeometryElement::eByPolygonVertex);
    uvs->SetReferenceMode(FbxGeometryElement::eIndexToDirect);
    for (const auto& value : values)
        uvs->GetDirectArray().Add(value);
    for (int index = 0; index < static_cast<int>(values.size()); ++index)
        uvs->GetIndexArray().Add(index);
}

bool WriteConcaveNgonFbx(const std::filesystem::path& path)
{
    FbxPtr<FbxManager> manager;
    FbxPtr<FbxIOSettings> ioSettings;
    FbxPtr<FbxScene> scene;
    if (!InitializeFbxScene("ConcaveNgonScene", manager, ioSettings, scene))
        return false;

    FbxMesh* mesh = FbxMesh::Create(scene.get(), "ConcaveNgonMesh");
    mesh->InitControlPoints(8);
    FbxVector4* controlPoints = mesh->GetControlPoints();
    controlPoints[0] = FbxVector4(0.0, 0.0, 0.0);
    controlPoints[1] = FbxVector4(3.0, 0.0, 0.0);
    controlPoints[2] = FbxVector4(3.0, 1.0, 0.0);
    controlPoints[3] = FbxVector4(1.0, 1.0, 0.0);
    controlPoints[4] = FbxVector4(1.0, 2.0, 0.0);
    controlPoints[5] = FbxVector4(3.0, 2.0, 0.0);
    controlPoints[6] = FbxVector4(3.0, 3.0, 0.0);
    controlPoints[7] = FbxVector4(0.0, 3.0, 0.0);

    AddPolygonVertexNormals(mesh, 8);

    FbxSurfacePhong* material = FbxSurfacePhong::Create(scene.get(), "ConcaveSurface");
    FbxNode* node = FbxNode::Create(scene.get(), "ConcaveNgonNode");
    node->SetNodeAttribute(mesh);
    node->AddMaterial(material);
    scene->GetRootNode()->AddChild(node);

    mesh->BeginPolygon(0);
    for (int index = 0; index < 8; ++index)
        mesh->AddPolygon(index);
    mesh->EndPolygon();

    return ExportScene(manager.get(), scene.get(), path);
}

bool WriteMultiMaterialPolygonFbx(const std::filesystem::path& path)
{
    FbxPtr<FbxManager> manager;
    FbxPtr<FbxIOSettings> ioSettings;
    FbxPtr<FbxScene> scene;
    if (!InitializeFbxScene("MultiMaterialScene", manager, ioSettings, scene))
        return false;

    FbxMesh* mesh = FbxMesh::Create(scene.get(), "MultiMaterialMesh");
    mesh->InitControlPoints(6);
    FbxVector4* controlPoints = mesh->GetControlPoints();
    controlPoints[0] = FbxVector4(0.0, 0.0, 0.0);
    controlPoints[1] = FbxVector4(1.0, 0.0, 0.0);
    controlPoints[2] = FbxVector4(0.0, 1.0, 0.0);
    controlPoints[3] = FbxVector4(2.0, 0.0, 0.0);
    controlPoints[4] = FbxVector4(3.0, 0.0, 0.0);
    controlPoints[5] = FbxVector4(2.0, 1.0, 0.0);
    AddPolygonVertexNormals(mesh, 6);

    FbxLayer* layer = mesh->GetLayer(0);
    if (!layer)
    {
        mesh->CreateLayer();
        layer = mesh->GetLayer(0);
    }

    FbxLayerElementMaterial* materialElement = FbxLayerElementMaterial::Create(mesh, "");
    materialElement->SetMappingMode(FbxLayerElement::eByPolygon);
    materialElement->SetReferenceMode(FbxLayerElement::eIndexToDirect);
    materialElement->GetIndexArray().Add(0);
    materialElement->GetIndexArray().Add(1);
    layer->SetMaterials(materialElement);

    FbxSurfacePhong* red = FbxSurfacePhong::Create(scene.get(), "RedSurface");
    red->Diffuse.Set(FbxDouble3(1.0, 0.0, 0.0));
    FbxSurfacePhong* blue = FbxSurfacePhong::Create(scene.get(), "BlueSurface");
    blue->Diffuse.Set(FbxDouble3(0.0, 0.0, 1.0));

    mesh->BeginPolygon(0);
    mesh->AddPolygon(0);
    mesh->AddPolygon(1);
    mesh->AddPolygon(2);
    mesh->EndPolygon();

    mesh->BeginPolygon(1);
    mesh->AddPolygon(3);
    mesh->AddPolygon(4);
    mesh->AddPolygon(5);
    mesh->EndPolygon();

    FbxNode* node = FbxNode::Create(scene.get(), "MultiMaterialNode");
    node->SetNodeAttribute(mesh);
    node->AddMaterial(red);
    node->AddMaterial(blue);
    scene->GetRootNode()->AddChild(node);

    return ExportScene(manager.get(), scene.get(), path);
}

bool WriteNodeLocalMaterialOrderFbx(const std::filesystem::path& path)
{
    FbxPtr<FbxManager> manager;
    FbxPtr<FbxIOSettings> ioSettings;
    FbxPtr<FbxScene> scene;
    if (!InitializeFbxScene("NodeLocalMaterialOrderScene", manager, ioSettings, scene))
        return false;

    FbxSurfacePhong* red = FbxSurfacePhong::Create(scene.get(), "SceneRed");
    red->Diffuse.Set(FbxDouble3(1.0, 0.0, 0.0));
    FbxSurfacePhong* blue = FbxSurfacePhong::Create(scene.get(), "SceneBlue");
    blue->Diffuse.Set(FbxDouble3(0.0, 0.0, 1.0));

    FbxMesh* mesh = FbxMesh::Create(scene.get(), "NodeLocalMaterialOrderMesh");
    mesh->InitControlPoints(6);
    FbxVector4* controlPoints = mesh->GetControlPoints();
    controlPoints[0] = FbxVector4(0.0, 0.0, 0.0);
    controlPoints[1] = FbxVector4(1.0, 0.0, 0.0);
    controlPoints[2] = FbxVector4(0.0, 1.0, 0.0);
    controlPoints[3] = FbxVector4(2.0, 0.0, 0.0);
    controlPoints[4] = FbxVector4(3.0, 0.0, 0.0);
    controlPoints[5] = FbxVector4(2.0, 1.0, 0.0);
    AddPolygonVertexNormals(mesh, 6);

    FbxLayer* layer = mesh->GetLayer(0);
    if (!layer)
    {
        mesh->CreateLayer();
        layer = mesh->GetLayer(0);
    }

    FbxLayerElementMaterial* materialElement = FbxLayerElementMaterial::Create(mesh, "");
    materialElement->SetMappingMode(FbxLayerElement::eByPolygon);
    materialElement->SetReferenceMode(FbxLayerElement::eIndexToDirect);
    materialElement->GetIndexArray().Add(0);
    materialElement->GetIndexArray().Add(1);
    layer->SetMaterials(materialElement);

    mesh->BeginPolygon(0);
    mesh->AddPolygon(0);
    mesh->AddPolygon(1);
    mesh->AddPolygon(2);
    mesh->EndPolygon();

    mesh->BeginPolygon(1);
    mesh->AddPolygon(3);
    mesh->AddPolygon(4);
    mesh->AddPolygon(5);
    mesh->EndPolygon();

    FbxNode* node = FbxNode::Create(scene.get(), "NodeLocalMaterialOrderNode");
    node->SetNodeAttribute(mesh);
    node->AddMaterial(blue);
    node->AddMaterial(red);
    scene->GetRootNode()->AddChild(node);

    return ExportScene(manager.get(), scene.get(), path);
}

bool WriteInvalidNodeMaterialSlotFbx(const std::filesystem::path& path)
{
    FbxPtr<FbxManager> manager;
    FbxPtr<FbxIOSettings> ioSettings;
    FbxPtr<FbxScene> scene;
    if (!InitializeFbxScene("InvalidNodeMaterialSlotScene", manager, ioSettings, scene))
        return false;

    FbxSurfacePhong* red = FbxSurfacePhong::Create(scene.get(), "SceneRed");
    red->Diffuse.Set(FbxDouble3(1.0, 0.0, 0.0));
    FbxSurfacePhong* blue = FbxSurfacePhong::Create(scene.get(), "SceneBlue");
    blue->Diffuse.Set(FbxDouble3(0.0, 0.0, 1.0));

    FbxMesh* mesh = FbxMesh::Create(scene.get(), "InvalidNodeMaterialSlotMesh");
    mesh->InitControlPoints(3);
    FbxVector4* controlPoints = mesh->GetControlPoints();
    controlPoints[0] = FbxVector4(0.0, 0.0, 0.0);
    controlPoints[1] = FbxVector4(1.0, 0.0, 0.0);
    controlPoints[2] = FbxVector4(0.0, 1.0, 0.0);
    AddPolygonVertexNormals(mesh, 3);

    FbxLayer* layer = mesh->GetLayer(0);
    if (!layer)
    {
        mesh->CreateLayer();
        layer = mesh->GetLayer(0);
    }

    FbxLayerElementMaterial* materialElement = FbxLayerElementMaterial::Create(mesh, "");
    materialElement->SetMappingMode(FbxLayerElement::eAllSame);
    materialElement->SetReferenceMode(FbxLayerElement::eIndexToDirect);
    materialElement->GetIndexArray().Add(1);
    layer->SetMaterials(materialElement);

    mesh->BeginPolygon(1);
    mesh->AddPolygon(0);
    mesh->AddPolygon(1);
    mesh->AddPolygon(2);
    mesh->EndPolygon();

    FbxNode* node = FbxNode::Create(scene.get(), "InvalidNodeMaterialSlotNode");
    node->SetNodeAttribute(mesh);
    node->AddMaterial(red);
    scene->GetRootNode()->AddChild(node);

    FbxNode* materialLibraryNode = FbxNode::Create(scene.get(), "MaterialLibraryNode");
    materialLibraryNode->AddMaterial(blue);
    scene->GetRootNode()->AddChild(materialLibraryNode);

    return ExportScene(manager.get(), scene.get(), path);
}

bool WriteTangentAndMultiUvFbx(const std::filesystem::path& path)
{
    FbxPtr<FbxManager> manager;
    FbxPtr<FbxIOSettings> ioSettings;
    FbxPtr<FbxScene> scene;
    if (!InitializeFbxScene("TangentScene", manager, ioSettings, scene))
        return false;

    FbxMesh* mesh = FbxMesh::Create(scene.get(), "TangentMesh");
    mesh->InitControlPoints(3);
    FbxVector4* controlPoints = mesh->GetControlPoints();
    controlPoints[0] = FbxVector4(0.0, 0.0, 0.0);
    controlPoints[1] = FbxVector4(1.0, 0.0, 0.0);
    controlPoints[2] = FbxVector4(0.0, 1.0, 0.0);
    AddPolygonVertexNormals(mesh, 3);
    AddPolygonVertexUvSet(mesh, "UVSet0", {FbxVector2(0.0, 0.0), FbxVector2(1.0, 0.0), FbxVector2(0.0, 1.0)});
    AddPolygonVertexUvSet(mesh, "UVSet1", {FbxVector2(0.25, 0.25), FbxVector2(0.75, 0.25), FbxVector2(0.25, 0.75)});

    FbxGeometryElementTangent* tangents = mesh->CreateElementTangent();
    tangents->SetMappingMode(FbxGeometryElement::eByPolygonVertex);
    tangents->SetReferenceMode(FbxGeometryElement::eIndexToDirect);
    FbxGeometryElementBinormal* binormals = mesh->CreateElementBinormal();
    binormals->SetMappingMode(FbxGeometryElement::eByPolygonVertex);
    binormals->SetReferenceMode(FbxGeometryElement::eIndexToDirect);
    for (int index = 0; index < 3; ++index)
    {
        tangents->GetDirectArray().Add(FbxVector4(1.0, 0.0, 0.0, 0.0));
        tangents->GetIndexArray().Add(index);
        binormals->GetDirectArray().Add(FbxVector4(0.0, 1.0, 0.0, 0.0));
        binormals->GetIndexArray().Add(index);
    }

    FbxSurfacePhong* material = FbxSurfacePhong::Create(scene.get(), "TangentSurface");
    FbxNode* node = FbxNode::Create(scene.get(), "TangentNode");
    node->SetNodeAttribute(mesh);
    node->AddMaterial(material);
    scene->GetRootNode()->AddChild(node);

    mesh->BeginPolygon(0);
    mesh->AddPolygon(0);
    mesh->AddPolygon(1);
    mesh->AddPolygon(2);
    mesh->EndPolygon();

    return ExportScene(manager.get(), scene.get(), path);
}

bool WriteSharedMeshFbx(const std::filesystem::path& path)
{
    FbxPtr<FbxManager> manager;
    FbxPtr<FbxIOSettings> ioSettings;
    FbxPtr<FbxScene> scene;
    if (!InitializeFbxScene("SharedMeshScene", manager, ioSettings, scene))
        return false;

    FbxMesh* mesh = FbxMesh::Create(scene.get(), "SharedMesh");
    mesh->InitControlPoints(3);
    FbxVector4* controlPoints = mesh->GetControlPoints();
    controlPoints[0] = FbxVector4(0.0, 0.0, 0.0);
    controlPoints[1] = FbxVector4(1.0, 0.0, 0.0);
    controlPoints[2] = FbxVector4(0.0, 1.0, 0.0);
    AddPolygonVertexNormals(mesh, 3);
    mesh->BeginPolygon(0);
    mesh->AddPolygon(0);
    mesh->AddPolygon(1);
    mesh->AddPolygon(2);
    mesh->EndPolygon();

    FbxSurfacePhong* material = FbxSurfacePhong::Create(scene.get(), "SharedSurface");

    FbxNode* left = FbxNode::Create(scene.get(), "SharedLeft");
    left->SetNodeAttribute(mesh);
    left->AddMaterial(material);
    scene->GetRootNode()->AddChild(left);

    FbxNode* right = FbxNode::Create(scene.get(), "SharedRight");
    right->SetNodeAttribute(mesh);
    right->LclTranslation.Set(FbxDouble3(2.0, 0.0, 0.0));
    right->AddMaterial(FbxSurfacePhong::Create(scene.get(), "RightSurface"));
    scene->GetRootNode()->AddChild(right);

    return ExportScene(manager.get(), scene.get(), path);
}

double PolygonArea(const std::vector<std::array<double, 2>>& polygon)
{
    double area = 0.0;
    for (size_t index = 0u; index < polygon.size(); ++index)
    {
        const auto& current = polygon[index];
        const auto& next = polygon[(index + 1u) % polygon.size()];
        area += current[0] * next[1] - next[0] * current[1];
    }
    return std::fabs(area) * 0.5;
}

double TriangleArea(
    const NLS::Render::Vertex& a,
    const NLS::Render::Vertex& b,
    const NLS::Render::Vertex& c)
{
    return std::fabs(
        (static_cast<double>(a.position[0]) * (static_cast<double>(b.position[1]) - static_cast<double>(c.position[1]))) +
        (static_cast<double>(b.position[0]) * (static_cast<double>(c.position[1]) - static_cast<double>(a.position[1]))) +
        (static_cast<double>(c.position[0]) * (static_cast<double>(a.position[1]) - static_cast<double>(b.position[1])))) *
        0.5;
}

bool PointInPolygon(const std::vector<std::array<double, 2>>& polygon, const double x, const double y)
{
    bool inside = false;
    for (size_t index = 0u, previous = polygon.size() - 1u; index < polygon.size(); previous = index++)
    {
        const auto& a = polygon[index];
        const auto& b = polygon[previous];
        if (((a[1] > y) != (b[1] > y)) &&
            (x < (b[0] - a[0]) * (y - a[1]) / (b[1] - a[1]) + a[0]))
        {
            inside = !inside;
        }
    }
    return inside;
}

void ExpectPosition(
    const NLS::Render::Vertex& vertex,
    const float x,
    const float y,
    const float z)
{
    EXPECT_FLOAT_EQ(vertex.position[0], x);
    EXPECT_FLOAT_EQ(vertex.position[1], y);
    EXPECT_FLOAT_EQ(vertex.position[2], z);
}
#endif
}

#if NLS_HAS_AUTODESK_FBX_SDK
TEST(FbxSdkIntegrationContractTests, FbxSdkParserImportsSkinnedMeshWeightsAndAnimation)
{
    const auto modelsRoot = std::filesystem::path(NLS_ASSIMP_TEST_MODELS);
    ASSERT_FALSE(modelsRoot.empty());
    const auto sourcePath = modelsRoot / "FBX" / "animation_with_skeleton.fbx";
    ASSERT_TRUE(std::filesystem::is_regular_file(sourcePath)) << sourcePath;

    NLS::Render::FbxSdkParser parser;
    std::vector<NLS::Render::ParsedMeshData> meshes;
    std::vector<std::string> materials;
    NLS::Animation::ImportSettings settings;
    settings.sourceId = "sdk-animation-fixture";
    NLS::Render::ModelReadRequest parserRequest{sourcePath.string()};
    parserRequest.flags = NLS::Render::EModelParserFlags::TRIANGULATE;
    parserRequest.purpose = NLS::Render::ModelReadPurpose::Scene;
    parserRequest.sceneKey = settings.sourceId;
    parserRequest.settings.importAnimations = settings.importAnimations;
    parserRequest.settings.importSkeleton = settings.importSkeleton;
    parserRequest.settings.animationSampleRate = settings.sampleRate;
    parserRequest.settings.animationTakes = settings.takes;
    parserRequest.settings.globalScale = settings.globalScale;
    parserRequest.targetSkeleton = settings.targetSkeleton;
    auto parserResult = parser.Read(parserRequest);
    ASSERT_TRUE(parserResult.document.has_value()) << parserResult.error;
    meshes = std::move(parserResult.document->geometry);
    materials = std::move(parserResult.document->materials);

    NLS::Render::ImportedScene scene;
    scene = std::move(parserResult.document->scene);
    ASSERT_TRUE(scene.animationData);
    std::string error;
    ASSERT_TRUE(scene.animationData->Validate(error)) << error;
    ASSERT_FALSE(scene.animationData->skins.empty());
    ASSERT_FALSE(scene.animationData->meshes.empty());
    ASSERT_FALSE(scene.animationData->clips.empty());
    const auto& vertices = scene.animationData->meshes.front().vertices;
    ASSERT_FALSE(vertices.empty());
    EXPECT_TRUE(std::any_of(vertices.begin(), vertices.end(), [](const auto& vertex)
    {
        return std::accumulate(vertex.influence.weights.begin(), vertex.influence.weights.end(), 0u) == 65535u;
    })) << "The imported skinned mesh must retain normalized joint weights.";
}

TEST(FbxSdkIntegrationContractTests, FbxSdkParserTriangulatesQuadPolygonsWithoutFbxSceneTriangulate)
{
    const auto root = MakeFbxSdkImportTestRoot("NullusFbxSdkQuadPolygonTests");
    const auto sourcePath = root / "QuadPolygon.fbx";
    ASSERT_TRUE(WriteQuadPolygonFbx(sourcePath));

    NLS::Render::FbxSdkParser parser;
    std::vector<NLS::Render::ParsedMeshData> meshes;
    std::vector<std::string> materials;
    NLS::Render::ModelReadRequest parserRequest{sourcePath.string()};
    parserRequest.flags = NLS::Render::EModelParserFlags::NONE;
    parserRequest.purpose = NLS::Render::ModelReadPurpose::BakedMesh;
    auto parserResult = parser.Read(parserRequest);
    ASSERT_TRUE(parserResult.document.has_value()) << parserResult.error;
    meshes = std::move(parserResult.document->geometry);
    materials = std::move(parserResult.document->materials);

    ASSERT_EQ(meshes.size(), 1u);
    ASSERT_EQ(meshes[0].vertices.size(), 6u);
    ASSERT_EQ(meshes[0].indices.size(), 6u);
    for (uint32_t index = 0u; index < 6u; ++index)
        EXPECT_EQ(meshes[0].indices[index], index);

    ExpectPosition(meshes[0].vertices[0], 0.0f, 0.0f, 0.0f);
    ExpectPosition(meshes[0].vertices[1], 1.0f, 0.0f, 0.0f);
    ExpectPosition(meshes[0].vertices[2], 1.0f, 1.0f, 0.0f);
    ExpectPosition(meshes[0].vertices[3], 0.0f, 0.0f, 0.0f);
    ExpectPosition(meshes[0].vertices[4], 1.0f, 1.0f, 0.0f);
    ExpectPosition(meshes[0].vertices[5], 0.0f, 1.0f, 0.0f);

    std::filesystem::remove_all(root);
}

TEST(FbxSdkIntegrationContractTests, FbxSdkParserTriangulatesConcaveNgonsWithoutFanOverlap)
{
    const auto root = MakeFbxSdkImportTestRoot("NullusFbxSdkConcaveNgonTests");
    const auto sourcePath = root / "ConcaveNgon.fbx";
    ASSERT_TRUE(WriteConcaveNgonFbx(sourcePath));

    NLS::Render::FbxSdkParser parser;
    std::vector<NLS::Render::ParsedMeshData> meshes;
    std::vector<std::string> materials;
    NLS::Render::ModelReadRequest parserRequest{sourcePath.string()};
    parserRequest.flags = NLS::Render::EModelParserFlags::NONE;
    parserRequest.purpose = NLS::Render::ModelReadPurpose::BakedMesh;
    auto parserResult = parser.Read(parserRequest);
    ASSERT_TRUE(parserResult.document.has_value()) << parserResult.error;
    meshes = std::move(parserResult.document->geometry);
    materials = std::move(parserResult.document->materials);

    ASSERT_EQ(meshes.size(), 1u);
    ASSERT_EQ(meshes[0].vertices.size(), 18u);
    ASSERT_EQ(meshes[0].indices.size(), 18u);

    const std::vector<std::array<double, 2>> polygon = {
        std::array<double, 2>{0.0, 0.0},
        std::array<double, 2>{3.0, 0.0},
        std::array<double, 2>{3.0, 1.0},
        std::array<double, 2>{1.0, 1.0},
        std::array<double, 2>{1.0, 2.0},
        std::array<double, 2>{3.0, 2.0},
        std::array<double, 2>{3.0, 3.0},
        std::array<double, 2>{0.0, 3.0}
    };

    double triangleArea = 0.0;
    for (size_t vertexIndex = 0u; vertexIndex < meshes[0].vertices.size(); vertexIndex += 3u)
    {
        const auto& a = meshes[0].vertices[vertexIndex + 0u];
        const auto& b = meshes[0].vertices[vertexIndex + 1u];
        const auto& c = meshes[0].vertices[vertexIndex + 2u];
        triangleArea += TriangleArea(a, b, c);

        const double centroidX =
            (static_cast<double>(a.position[0]) + static_cast<double>(b.position[0]) + static_cast<double>(c.position[0])) /
            3.0;
        const double centroidY =
            (static_cast<double>(a.position[1]) + static_cast<double>(b.position[1]) + static_cast<double>(c.position[1])) /
            3.0;
        EXPECT_TRUE(PointInPolygon(polygon, centroidX, centroidY))
            << "triangle centroid outside polygon at " << centroidX << ", " << centroidY;
    }

    EXPECT_NEAR(triangleArea, PolygonArea(polygon), 1e-5);

    std::filesystem::remove_all(root);
}

TEST(FbxSdkIntegrationContractTests, FbxSdkParserSplitsPolygonMeshByFaceMaterialIntoScenePrimitives)
{
    const auto root = MakeFbxSdkImportTestRoot("NullusFbxSdkMultiMaterialTests");
    const auto sourcePath = root / "MultiMaterial.fbx";
    ASSERT_TRUE(WriteMultiMaterialPolygonFbx(sourcePath));

    NLS::Render::FbxSdkParser parser;
    std::vector<NLS::Render::ParsedMeshData> meshes;
    std::vector<std::string> materials;
    NLS::Render::ModelReadRequest parserRequest{sourcePath.string()};
    parserRequest.flags = NLS::Render::EModelParserFlags::NONE;
    parserRequest.purpose = NLS::Render::ModelReadPurpose::Scene;
    auto parserResult = parser.Read(parserRequest);
    ASSERT_TRUE(parserResult.document.has_value()) << parserResult.error;
    meshes = std::move(parserResult.document->geometry);
    materials = std::move(parserResult.document->materials);

    ASSERT_EQ(materials.size(), 2u);
    ASSERT_EQ(meshes.size(), 2u);
    EXPECT_EQ(meshes[0].materialIndex, 0u);
    EXPECT_EQ(meshes[1].materialIndex, 1u);
    EXPECT_EQ(meshes[0].sourceKey, "parser/mesh/0");
    EXPECT_EQ(meshes[0].primitiveIndex, 0u);
    EXPECT_EQ(meshes[1].sourceKey, "parser/mesh/0");
    EXPECT_EQ(meshes[1].primitiveIndex, 1u);
    ASSERT_EQ(meshes[0].vertices.size(), 3u);
    ASSERT_EQ(meshes[1].vertices.size(), 3u);

    NLS::Render::ImportedScene scene;
    scene = std::move(parserResult.document->scene);

    ASSERT_EQ(scene.meshes.size(), 1u);
    EXPECT_EQ(scene.meshes[0].sourceKey, "parser/mesh/0");
    EXPECT_EQ(scene.meshes[0].primitiveCount, 2u);
    ASSERT_EQ(scene.meshes[0].primitives.size(), 2u);
    EXPECT_EQ(scene.meshes[0].primitives[0].materialKey, "parser/material/0");
    EXPECT_EQ(scene.meshes[0].primitives[1].materialKey, "parser/material/1");

    const auto* node = FindNodeByName(scene, "MultiMaterialNode");
    ASSERT_NE(node, nullptr);
    EXPECT_EQ(node->meshKey, "parser/mesh/0");

    std::filesystem::remove_all(root);
}

TEST(FbxSdkIntegrationContractTests, FbxSdkParserMapsPolygonMaterialsThroughNodeLocalSlots)
{
    const auto root = MakeFbxSdkImportTestRoot("NullusFbxSdkNodeLocalMaterialOrderTests");
    const auto sourcePath = root / "NodeLocalMaterialOrder.fbx";
    ASSERT_TRUE(WriteNodeLocalMaterialOrderFbx(sourcePath));

    NLS::Render::FbxSdkParser parser;
    std::vector<NLS::Render::ParsedMeshData> meshes;
    std::vector<std::string> materials;
    NLS::Render::ModelReadRequest parserRequest{sourcePath.string()};
    parserRequest.flags = NLS::Render::EModelParserFlags::NONE;
    parserRequest.purpose = NLS::Render::ModelReadPurpose::Scene;
    auto parserResult = parser.Read(parserRequest);
    ASSERT_TRUE(parserResult.document.has_value()) << parserResult.error;
    meshes = std::move(parserResult.document->geometry);
    materials = std::move(parserResult.document->materials);

    ASSERT_EQ(materials.size(), 2u);
    EXPECT_EQ(materials[0], "SceneRed");
    EXPECT_EQ(materials[1], "SceneBlue");
    ASSERT_EQ(meshes.size(), 2u);
    EXPECT_EQ(meshes[0].materialIndex, 1u);
    EXPECT_EQ(meshes[1].materialIndex, 0u);

    NLS::Render::ImportedScene scene;
    scene = std::move(parserResult.document->scene);

    ASSERT_EQ(scene.meshes.size(), 1u);
    ASSERT_EQ(scene.meshes[0].primitives.size(), 2u);
    EXPECT_EQ(scene.meshes[0].primitives[0].materialKey, "parser/material/1");
    EXPECT_EQ(scene.meshes[0].primitives[1].materialKey, "parser/material/0");

    std::filesystem::remove_all(root);
}

TEST(FbxSdkIntegrationContractTests, FbxSdkParserLeavesInvalidNodeLocalMaterialSlotsUnbound)
{
    const auto root = MakeFbxSdkImportTestRoot("NullusFbxSdkInvalidNodeMaterialSlotTests");
    const auto sourcePath = root / "InvalidNodeMaterialSlot.fbx";
    ASSERT_TRUE(WriteInvalidNodeMaterialSlotFbx(sourcePath));

    NLS::Render::FbxSdkParser parser;
    std::vector<NLS::Render::ParsedMeshData> meshes;
    std::vector<std::string> materials;
    NLS::Render::ModelReadRequest parserRequest{sourcePath.string()};
    parserRequest.flags = NLS::Render::EModelParserFlags::NONE;
    parserRequest.purpose = NLS::Render::ModelReadPurpose::Scene;
    auto parserResult = parser.Read(parserRequest);
    ASSERT_TRUE(parserResult.document.has_value()) << parserResult.error;
    meshes = std::move(parserResult.document->geometry);
    materials = std::move(parserResult.document->materials);

    ASSERT_GE(materials.size(), 2u);
    ASSERT_EQ(meshes.size(), 1u);
    EXPECT_EQ(meshes[0].materialIndex, std::numeric_limits<uint32_t>::max());

    NLS::Render::ImportedScene scene;
    scene = std::move(parserResult.document->scene);

    ASSERT_EQ(scene.meshes.size(), 1u);
    ASSERT_EQ(scene.meshes[0].primitives.size(), 1u);
    EXPECT_TRUE(scene.meshes[0].primitives[0].materialKey.empty());

    std::filesystem::remove_all(root);
}

TEST(FbxSdkIntegrationContractTests, FbxSdkParserImportsTangentsBinormalsAndUvLayerAttributes)
{
    const auto root = MakeFbxSdkImportTestRoot("NullusFbxSdkTangentTests");
    const auto sourcePath = root / "Tangent.fbx";
    ASSERT_TRUE(WriteTangentAndMultiUvFbx(sourcePath));

    NLS::Render::FbxSdkParser parser;
    std::vector<NLS::Render::ParsedMeshData> meshes;
    std::vector<std::string> materials;
    NLS::Render::ModelReadRequest parserRequest{sourcePath.string()};
    parserRequest.flags = NLS::Render::EModelParserFlags::NONE;
    parserRequest.purpose = NLS::Render::ModelReadPurpose::BakedMesh;
    auto parserResult = parser.Read(parserRequest);
    ASSERT_TRUE(parserResult.document.has_value()) << parserResult.error;
    meshes = std::move(parserResult.document->geometry);
    materials = std::move(parserResult.document->materials);

    ASSERT_EQ(meshes.size(), 1u);
    ASSERT_EQ(meshes[0].vertices.size(), 3u);
    for (const auto& vertex : meshes[0].vertices)
    {
        EXPECT_FLOAT_EQ(vertex.tangent[0], 1.0f);
        EXPECT_FLOAT_EQ(vertex.tangent[1], 0.0f);
        EXPECT_FLOAT_EQ(vertex.tangent[2], 0.0f);
        EXPECT_FLOAT_EQ(vertex.bitangent[0], 0.0f);
        EXPECT_FLOAT_EQ(vertex.bitangent[1], 1.0f);
        EXPECT_FLOAT_EQ(vertex.bitangent[2], 0.0f);
    }

    NLS::Render::ImportedScene scene;
    scene = std::move(parserResult.document->scene);

    ASSERT_EQ(scene.meshes.size(), 1u);
    const auto& attributes = scene.meshes[0].attributes;
    EXPECT_NE(std::find(attributes.begin(), attributes.end(), "POSITION"), attributes.end());
    EXPECT_NE(std::find(attributes.begin(), attributes.end(), "NORMAL"), attributes.end());
    EXPECT_NE(std::find(attributes.begin(), attributes.end(), "TANGENT"), attributes.end());
    EXPECT_NE(std::find(attributes.begin(), attributes.end(), "BINORMAL"), attributes.end());
    EXPECT_NE(std::find(attributes.begin(), attributes.end(), "TEXCOORD_0"), attributes.end());
    EXPECT_NE(std::find(attributes.begin(), attributes.end(), "TEXCOORD_1"), attributes.end());

    NLS::Render::FbxSdkParser flippedParser;
    std::vector<NLS::Render::ParsedMeshData> flippedMeshes;
    std::vector<std::string> flippedMaterials;
    NLS::Render::ModelReadRequest flippedParserRequest{sourcePath.string()};
    flippedParserRequest.flags = NLS::Render::EModelParserFlags::FLIP_UVS;
    flippedParserRequest.purpose = NLS::Render::ModelReadPurpose::BakedMesh;
    auto flippedParserResult = flippedParser.Read(flippedParserRequest);
    ASSERT_TRUE(flippedParserResult.document.has_value()) << flippedParserResult.error;
    flippedMeshes = std::move(flippedParserResult.document->geometry);
    flippedMaterials = std::move(flippedParserResult.document->materials);
    ASSERT_EQ(flippedMeshes.size(), meshes.size());
    ASSERT_EQ(flippedMeshes[0].vertices.size(), meshes[0].vertices.size());
    for (size_t vertexIndex = 0u; vertexIndex < meshes[0].vertices.size(); ++vertexIndex)
    {
        EXPECT_FLOAT_EQ(
            flippedMeshes[0].vertices[vertexIndex].texCoords[1],
            1.0f - meshes[0].vertices[vertexIndex].texCoords[1])
            << "FBX UV origin conversion must run exactly once after the complete scene is parsed.";
    }

    std::filesystem::remove_all(root);
}

TEST(FbxSdkIntegrationContractTests, FbxSdkParserReusesSharedMeshDataForMultipleNodes)
{
    const auto root = MakeFbxSdkImportTestRoot("NullusFbxSdkSharedMeshTests");
    const auto sourcePath = root / "SharedMesh.fbx";
    ASSERT_TRUE(WriteSharedMeshFbx(sourcePath));

    NLS::Render::FbxSdkParser parser;
    std::vector<NLS::Render::ParsedMeshData> meshes;
    std::vector<std::string> materials;
    NLS::Render::ModelReadRequest parserRequest{sourcePath.string()};
    parserRequest.flags = NLS::Render::EModelParserFlags::NONE;
    parserRequest.purpose = NLS::Render::ModelReadPurpose::Scene;
    auto parserResult = parser.Read(parserRequest);
    ASSERT_TRUE(parserResult.document.has_value()) << parserResult.error;
    meshes = std::move(parserResult.document->geometry);
    materials = std::move(parserResult.document->materials);

    ASSERT_EQ(meshes.size(), 1u);
    EXPECT_EQ(meshes[0].sourceKey, "parser/mesh/0");

    NLS::Render::ImportedScene scene;
    scene = std::move(parserResult.document->scene);

    ASSERT_EQ(scene.meshes.size(), 1u);
    const auto* left = FindNodeByName(scene, "SharedLeft");
    const auto* right = FindNodeByName(scene, "SharedRight");
    ASSERT_NE(left, nullptr);
    ASSERT_NE(right, nullptr);
    EXPECT_EQ(left->meshKey, "parser/mesh/0");
    EXPECT_EQ(right->meshKey, "parser/mesh/0");
    ASSERT_EQ(scene.meshes.front().primitives.size(), 1u);
    ASSERT_EQ(scene.materials.size(), 2u);
    const auto& source = scene.meshes.front();
    EXPECT_EQ(left->MaterialForSection(source, 0), scene.materials[0].sourceKey);
    EXPECT_EQ(right->MaterialForSection(source, 0), scene.materials[1].sourceKey);

    std::filesystem::remove_all(root);
}
#endif

#if NLS_HAS_AUTODESK_FBX_SDK
TEST(FbxSdkIntegrationContractTests, GlobalScaleKeepsEditorHelperFbxModelsAtIconScale)
{
    const auto root = std::filesystem::path(NLS_ROOT_DIR);
    const std::vector<std::filesystem::path> helperModels = {
        root / "App/Assets/Editor/Models/Camera.fbx",
        root / "App/Assets/Editor/Models/Vertical_Plane.fbx"
    };
    const auto flags =
        NLS::Render::EModelParserFlags::TRIANGULATE |
        NLS::Render::EModelParserFlags::GLOBAL_SCALE;
    const auto flagsWithoutGlobalScale =
        NLS::Render::EModelParserFlags::TRIANGULATE;

    for (const auto& helperModel : helperModels)
    {
        NLS::Render::FbxSdkParser parser;
        std::vector<NLS::Render::ParsedMeshData> meshes;
        std::vector<std::string> materials;

        NLS::Render::ModelReadRequest parserRequest{helperModel.string()};
        parserRequest.flags = flags;
        parserRequest.purpose = NLS::Render::ModelReadPurpose::BakedMesh;
        auto parserResult = parser.Read(parserRequest);
        ASSERT_TRUE(parserResult.document.has_value()) << parserResult.error;
        meshes = std::move(parserResult.document->geometry);
        materials = std::move(parserResult.document->materials);
        ASSERT_FALSE(meshes.empty()) << helperModel.string();

        const float scaledMaxPosition = MaxAbsVertexPosition(meshes);
        EXPECT_GT(scaledMaxPosition, 0.25f) << helperModel.string();
        EXPECT_LT(scaledMaxPosition, 2.0f) << helperModel.string();

        NLS::Render::FbxSdkParser unscaledParser;
        std::vector<NLS::Render::ParsedMeshData> unscaledMeshes;
        std::vector<std::string> unscaledMaterials;
        NLS::Render::ModelReadRequest unscaledParserRequest{helperModel.string()};
        unscaledParserRequest.flags = flagsWithoutGlobalScale;
        unscaledParserRequest.purpose = NLS::Render::ModelReadPurpose::BakedMesh;
        auto unscaledParserResult = unscaledParser.Read(unscaledParserRequest);
        ASSERT_TRUE(unscaledParserResult.document.has_value()) << unscaledParserResult.error;
        unscaledMeshes = std::move(unscaledParserResult.document->geometry);
        unscaledMaterials = std::move(unscaledParserResult.document->materials);
        ASSERT_FALSE(unscaledMeshes.empty()) << helperModel.string();

        EXPECT_GT(MaxAbsVertexPosition(unscaledMeshes), scaledMaxPosition * 50.0f)
            << helperModel.string();
    }
}

TEST(FbxSdkIntegrationContractTests, GlobalScalePreservesUnbakedNodeScaleWhileScalingPositions)
{
    const auto helperModel = std::filesystem::path(NLS_ROOT_DIR) / "App/Assets/Editor/Models/Arrow_Picking.fbx";
    const auto flags =
        NLS::Render::EModelParserFlags::TRIANGULATE |
        NLS::Render::EModelParserFlags::GLOBAL_SCALE;
    const auto flagsWithoutGlobalScale =
        NLS::Render::EModelParserFlags::TRIANGULATE;

    NLS::Render::FbxSdkParser parser;
    std::vector<NLS::Render::ParsedMeshData> meshes;
    std::vector<std::string> materials;

    NLS::Render::ModelReadRequest parserRequest{helperModel.string()};
    parserRequest.flags = flags;
    parserRequest.purpose = NLS::Render::ModelReadPurpose::Scene;
    auto parserResult = parser.Read(parserRequest);
    ASSERT_TRUE(parserResult.document.has_value()) << parserResult.error;
    meshes = std::move(parserResult.document->geometry);
    materials = std::move(parserResult.document->materials);
    ASSERT_FALSE(meshes.empty());

    NLS::Render::ImportedScene scene;
    scene = std::move(parserResult.document->scene);

    const auto* cylinderNode = FindNodeByName(scene, "Cylinder");
    ASSERT_NE(cylinderNode, nullptr);
    ASSERT_EQ(cylinderNode->translation.size(), 3u);
    ASSERT_EQ(cylinderNode->scale.size(), 3u);

    EXPECT_LT(MaxAbsVertexPosition(meshes), 2.0f);
    EXPECT_NEAR(cylinderNode->translation[0], 0.0, 1e-5);
    EXPECT_NEAR(cylinderNode->translation[1], 0.0, 1e-5);
    EXPECT_NEAR(cylinderNode->translation[2], 0.65, 1e-5);
    EXPECT_NEAR(cylinderNode->scale[0], 100.0, 1e-5);
    EXPECT_NEAR(cylinderNode->scale[1], 100.0, 1e-5);
    EXPECT_NEAR(cylinderNode->scale[2], 100.0, 1e-5);

    NLS::Render::FbxSdkParser unscaledParser;
    std::vector<NLS::Render::ParsedMeshData> unscaledMeshes;
    std::vector<std::string> unscaledMaterials;

    NLS::Render::ModelReadRequest unscaledParserRequest{helperModel.string()};
    unscaledParserRequest.flags = flagsWithoutGlobalScale;
    unscaledParserRequest.purpose = NLS::Render::ModelReadPurpose::Scene;
    auto unscaledParserResult = unscaledParser.Read(unscaledParserRequest);
    ASSERT_TRUE(unscaledParserResult.document.has_value()) << unscaledParserResult.error;
    unscaledMeshes = std::move(unscaledParserResult.document->geometry);
    unscaledMaterials = std::move(unscaledParserResult.document->materials);
    ASSERT_FALSE(unscaledMeshes.empty());

    NLS::Render::ImportedScene unscaledScene;
    unscaledScene = std::move(unscaledParserResult.document->scene);

    const auto* unscaledCylinderNode = FindNodeByName(unscaledScene, "Cylinder");
    ASSERT_NE(unscaledCylinderNode, nullptr);
    ASSERT_EQ(unscaledCylinderNode->translation.size(), 3u);
    ASSERT_EQ(unscaledCylinderNode->scale.size(), 3u);

    EXPECT_GT(MaxAbsVertexPosition(unscaledMeshes), MaxAbsVertexPosition(meshes) * 50.0f);
    EXPECT_NEAR(unscaledCylinderNode->translation[2], 65.0, 1e-5);
    EXPECT_NEAR(unscaledCylinderNode->scale[0], 100.0, 1e-5);
    EXPECT_NEAR(unscaledCylinderNode->scale[1], 100.0, 1e-5);
    EXPECT_NEAR(unscaledCylinderNode->scale[2], 100.0, 1e-5);
}
#endif
