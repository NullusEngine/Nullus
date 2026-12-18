#include <assimp/Importer.hpp>
#include <assimp/DefaultIOSystem.h>
#include <assimp/config.h>
#include <assimp/scene.h>
#include <assimp/matrix4x4.h>
#include <assimp/postprocess.h>
#include <assimp/quaternion.h>

#include <algorithm>
#include <array>
#include <bit>
#include <charconv>
#include <chrono>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>

#include "Assets/ArtifactManifest.h"
#include "Debug/Logger.h"
#include "Rendering/Resources/Parsers/AssimpParser.h"
#include "Rendering/Resources/Parsers/AssimpAnimation.h"

namespace NLS::Render
{
namespace
{
// Protect Assimp's shared importer state only while ReadFile runs.
std::mutex& AssimpReadMutex()
{
    static std::mutex mutex;
    return mutex;
}

// Share only self-contained parses. Sidecar lookups depend on the source directory.
struct AssimpParseCacheEntry
{
    std::string key;
    bool hadExternalDependencies = false;
    std::vector<ParsedMeshData> meshes;
    std::vector<std::string> materials;
    std::vector<std::string> externalDependencies;
    ImportedScene scene;
};

std::mutex& AssimpParseCacheMutex()
{
    static std::mutex mutex;
    return mutex;
}

std::vector<AssimpParseCacheEntry>& AssimpParseCacheEntries()
{
    static std::vector<AssimpParseCacheEntry> entries;
    return entries;
}

std::string AssimpParseCacheKey(
    const std::string& fileName,
    const EModelParserFlags flags,
    const bool bakeNodeTransforms,
    const NLS::Animation::ImportSettings& animationSettings)
{
    const auto contentHash = NLS::Core::BuildArtifactStorageFileNameFromFile(fileName);
    if (contentHash.empty())
        return {};
    std::string key = contentHash;
    const auto append = [&](std::string_view value)
    {
        key += std::to_string(value.size());
        key += ':';
        key += value;
    };
    append(std::filesystem::path(fileName).extension().generic_string());
    append(std::to_string(static_cast<unsigned int>(flags)));
    append(bakeNodeTransforms ? "1" : "0");
    append(animationSettings.importSkeleton ? "1" : "0");
    append(animationSettings.importAnimations ? "1" : "0");
    append(std::to_string(std::bit_cast<uint64_t>(animationSettings.sampleRate)));
    append(std::to_string(std::bit_cast<uint64_t>(animationSettings.globalScale)));
    append(animationSettings.sourceId);
    append(animationSettings.axisConversion);
    append(animationSettings.unitConversion);
    append(std::to_string(static_cast<unsigned int>(animationSettings.fbxReader)));
    append(animationSettings.targetSkeleton ? animationSettings.targetSkeleton->Signature() : std::string{});
    for (const auto& take : animationSettings.takes)
        append(take);
    return key;
}

using NLS::Render::ImportedScene;
using NLS::Render::ImportedSceneMaterialChannel;
using NLS::Render::ImportedSceneNamedRecord;
using NLS::Render::ImportedSceneNode;
using NLS::Render::ImportedScenePrimitive;
using NLS::Render::SceneModelSourceFormat;

std::string DecodeUriPercentEscapesForAssimp(const std::string& uri)
{
	const auto hexValue = [](char c) -> std::optional<unsigned int>
	{
		if (c >= '0' && c <= '9')
			return static_cast<unsigned int>(c - '0');
		if (c >= 'a' && c <= 'f')
			return static_cast<unsigned int>(c - 'a' + 10);
		if (c >= 'A' && c <= 'F')
			return static_cast<unsigned int>(c - 'A' + 10);
		return std::nullopt;
	};

	std::string decoded;
	decoded.reserve(uri.size());
	for (size_t index = 0u; index < uri.size(); ++index)
	{
		if (uri[index] == '%' && index + 2u < uri.size())
		{
			const auto high = hexValue(uri[index + 1u]);
			const auto low = hexValue(uri[index + 2u]);
			if (high.has_value() && low.has_value())
			{
				decoded.push_back(static_cast<char>((*high << 4u) | *low));
				index += 2u;
				continue;
			}
		}

		decoded.push_back(uri[index]);
	}
	return decoded;
}

class DependencyTrackingIOSystem final : public Assimp::IOSystem
{
public:
	DependencyTrackingIOSystem(const std::filesystem::path& source, std::vector<std::string>& dependencies)
		: m_source(std::filesystem::absolute(source).lexically_normal()), m_dependencies(dependencies) {}

    bool HasExternalFileAccess() const { return m_externalFileAccess; }

    bool Exists(const char* path) const override
    {
        TrackAccess(path);
        if (m_default.Exists(path))
            return true;
        const auto resolved = ResolveCandidate(path);
        return resolved.has_value();
    }
    char getOsSeparator() const override { return m_default.getOsSeparator(); }
    bool ComparePaths(const char* first, const char* second) const override
	{
		return m_default.ComparePaths(first, second);
	}
	Assimp::IOStream* Open(const char* path, const char* mode = "rb") override
	{
        TrackAccess(path);
        auto* stream = m_default.Open(path, mode);
        std::filesystem::path openedFile(path);
		if (!stream && mode && mode[0] == 'r')
		{
			if (const auto resolved = ResolveCandidate(path))
			{
				stream = m_default.Open(resolved->string().c_str(), mode);
				if (stream)
					openedFile = *resolved;
			}
		}
		if (stream && mode && mode[0] == 'r')
		{
			const auto file = std::filesystem::absolute(openedFile).lexically_normal();
			const auto value = file.generic_string();
			if (file != m_source && std::find(m_dependencies.begin(), m_dependencies.end(), value) == m_dependencies.end())
				m_dependencies.push_back(value);
		}
		return stream;
	}
	void Close(Assimp::IOStream* stream) override { m_default.Close(stream); }

private:
	// DCC exporters percent-encode spaces and often write project-relative or
	// Windows-separator URIs for buffers/textures. Assimp probes the literal
	// path only, so fall back to the decoded URI resolved against the model
	// directory and its ancestors (the assets root among them).
	std::optional<std::filesystem::path> ResolveCandidate(const char* path) const
	{
		auto decoded = DecodeUriPercentEscapesForAssimp(path ? path : "");
		std::replace(decoded.begin(), decoded.end(), '\\', '/');
		const std::filesystem::path candidate(decoded);
		if (candidate.is_absolute())
			return std::filesystem::is_regular_file(candidate) ? std::optional(candidate.lexically_normal()) : std::nullopt;

		auto directory = m_source.parent_path();
		for (int depth = 0; depth < 5 && !directory.empty(); ++depth)
		{
			const auto probe = (directory / candidate).lexically_normal();
			if (std::filesystem::is_regular_file(probe))
				return probe;
			directory = directory.parent_path();
		}
		return std::nullopt;
	}

    void TrackAccess(const char* path) const
    {
        // Even a missing sidecar can change the next parse when it appears.
        if (!path || std::filesystem::absolute(path).lexically_normal() != m_source)
            m_externalFileAccess = true;
    }

    mutable bool m_externalFileAccess = false;
    Assimp::DefaultIOSystem m_default;
    std::filesystem::path m_source;
	std::vector<std::string>& m_dependencies;
};

struct AssimpTextureSlot
{
	aiTextureType type = aiTextureType_NONE;
	const char* channelName = "";
};

struct AssimpRawTextureSlot
{
	const char* propertyName = "";
	const char* channelName = "";
};

struct AssimpDirectionTransforms
{
	aiMatrix4x4 linear;
	aiMatrix4x4 normal;
};

struct FbxTexture
{
	uint64_t id = 0u;
	std::string name;
	std::string relativeFilename;
	std::string filename;
};

struct FbxConnection
{
	uint64_t sourceId = 0u;
	uint64_t destinationId = 0u;
	std::string propertyName;
};

struct FbxMaterialGraph
{
	std::unordered_map<uint64_t, FbxTexture> textures;
	std::unordered_map<uint64_t, std::string> materialNames;
	std::vector<FbxConnection> connections;
};

constexpr char kFbx3dsMaxBumpMapProperty[] = "3dsMax|Parameters|bump_map";
constexpr char kFbx3dsMaxBump2dConnectionPrefix[] = "3dsMax|ai_bump2d Parameters/Connections|";
constexpr char kFbxShaderPropertySuffix[] = ".shader";

std::string IndexedKey(const char* prefix, const uint32_t index)
{
	return std::string(prefix) + "/" + std::to_string(index);
}

constexpr int64_t kAssimpImportTimingLogThresholdMilliseconds = 100;
constexpr double kAssimpUnitScaleEpsilon = 1e-4;
constexpr float kAssimpDirectionLengthEpsilon = 1e-8f;

int64_t MillisecondsSince(const std::chrono::steady_clock::time_point start)
{
	return std::chrono::duration_cast<std::chrono::milliseconds>(
		std::chrono::steady_clock::now() - start).count();
}

std::string LowerExtension(const std::filesystem::path& path)
{
	auto extension = path.extension().string();
	std::transform(
		extension.begin(),
		extension.end(),
		extension.begin(),
		[](const unsigned char character)
		{
			return static_cast<char>(std::tolower(character));
		});
	return extension;
}

SceneModelSourceFormat SourceFormatForPath(const std::filesystem::path& path)
{
	const auto extension = LowerExtension(path);
	if (extension == ".fbx")
		return SceneModelSourceFormat::Fbx;
	if (extension == ".obj")
		return SceneModelSourceFormat::Obj;
	return SceneModelSourceFormat::Gltf;
}

void ConfigureAssimpImporterForEditorCache(
	Assimp::Importer& importer,
	const std::filesystem::path& sourcePath,
	const NLS::Animation::ImportSettings* animation = nullptr)
{
	const auto extension = LowerExtension(sourcePath);
	if (extension != ".fbx")
		return;

	importer.SetPropertyBool(AI_CONFIG_IMPORT_FBX_READ_CAMERAS, false);
	importer.SetPropertyBool(AI_CONFIG_IMPORT_FBX_READ_LIGHTS, false);
	importer.SetPropertyBool(AI_CONFIG_IMPORT_FBX_READ_ANIMATIONS, animation && animation->importAnimations);
	importer.SetPropertyBool(AI_CONFIG_IMPORT_FBX_READ_WEIGHTS, animation && animation->importSkeleton);
	importer.SetPropertyBool(AI_CONFIG_IMPORT_NO_SKELETON_MESHES, true);
	importer.SetPropertyInteger(AI_CONFIG_FAVOUR_SPEED, 1);
}

void LogAssimpImportTiming(
	const std::string& sourcePath,
	const char* stage,
	const int64_t elapsedMilliseconds,
	const uint32_t meshCount,
	const uint32_t materialCount)
{
	if (elapsedMilliseconds < kAssimpImportTimingLogThresholdMilliseconds)
		return;

	NLS_LOG_INFO(
		"[AssetImport][Assimp] " +
		std::string(stage) +
		" " +
		std::to_string(elapsedMilliseconds) +
		"ms meshes=" +
		std::to_string(meshCount) +
		" materials=" +
		std::to_string(materialCount) +
		" source=" +
		sourcePath);
}

std::string AiStringToStdString(const aiString& value)
{
	return value.length == 0u ? std::string{} : std::string(value.C_Str());
}

std::string_view TrimAsciiView(std::string_view value)
{
	const auto isSpace = [](const unsigned char character)
	{
		return std::isspace(character) != 0;
	};
	const auto first = std::find_if(value.begin(), value.end(), [&isSpace](const char character)
	{
		return !isSpace(static_cast<unsigned char>(character));
	});
	if (first == value.end())
		return {};
	const auto last = std::find_if(value.rbegin(), value.rend(), [&isSpace](const char character)
	{
		return !isSpace(static_cast<unsigned char>(character));
	}).base();
	return value.substr(
		static_cast<size_t>(std::distance(value.begin(), first)),
		static_cast<size_t>(std::distance(first, last)));
}

bool StartsWith(const std::string_view value, const std::string_view prefix)
{
	return value.size() >= prefix.size() && value.substr(0u, prefix.size()) == prefix;
}

std::string UnquoteFbxAscii(std::string_view value)
{
	value = TrimAsciiView(value);
	if (value.size() >= 2u && value.front() == '"' && value.back() == '"')
		value = value.substr(1u, value.size() - 2u);
	return std::string(value);
}

std::vector<std::string> SplitFbxAsciiFields(const std::string_view value)
{
	std::vector<std::string> fields;
	std::string field;
	bool inQuotes = false;
	for (const char character : value)
	{
		if (character == '"')
			inQuotes = !inQuotes;
		if (character == ',' && !inQuotes)
		{
			fields.emplace_back(TrimAsciiView(field));
			field.clear();
			continue;
		}
		field.push_back(character);
	}
	fields.emplace_back(TrimAsciiView(field));
	return fields;
}

std::optional<uint64_t> ParseFbxAsciiId(const std::string_view value)
{
	const auto trimmed = TrimAsciiView(value);
	if (trimmed.empty())
		return std::nullopt;
	int64_t signedValue = 0;
	const auto [signedEnd, signedError] = std::from_chars(
		trimmed.data(),
		trimmed.data() + trimmed.size(),
		signedValue);
	if (signedError == std::errc{} && signedEnd == trimmed.data() + trimmed.size())
		return static_cast<uint64_t>(signedValue);

	uint64_t unsignedValue = 0u;
	const auto [unsignedEnd, unsignedError] = std::from_chars(
		trimmed.data(),
		trimmed.data() + trimmed.size(),
		unsignedValue);
	if (unsignedError == std::errc{} && unsignedEnd == trimmed.data() + trimmed.size())
		return unsignedValue;
	return std::nullopt;
}

bool ParseFbxAsciiObjectHeader(
	const std::string_view line,
	const std::string_view prefix,
	uint64_t& id,
	std::string& name)
{
	if (!StartsWith(line, prefix))
		return false;
	const auto fields = SplitFbxAsciiFields(line.substr(prefix.size()));
	if (fields.size() < 2u)
		return false;
	const auto parsedId = ParseFbxAsciiId(fields[0]);
	if (!parsedId)
		return false;
	id = *parsedId;
	name = UnquoteFbxAscii(fields[1]);
	return true;
}

int FbxAsciiBraceDelta(const std::string_view line)
{
	int delta = 0;
	bool inQuotes = false;
	for (const char character : line)
	{
		if (character == '"')
			inQuotes = !inQuotes;
		else if (!inQuotes && character == '{')
			++delta;
		else if (!inQuotes && character == '}')
			--delta;
	}
	return delta;
}

std::string ParseFbxAsciiStringProperty(const std::string_view line)
{
	const auto separator = line.find(':');
	return separator == std::string::npos ? std::string{} : UnquoteFbxAscii(line.substr(separator + 1u));
}

bool ReadFbxAsciiMaterialGraph(const std::filesystem::path& sourcePath, FbxMaterialGraph& graph)
{
	std::ifstream input(sourcePath, std::ios::binary);
	if (!input)
		return false;

	std::optional<FbxTexture> activeTexture;
	int textureBraceDepth = 0;
	std::string rawLine;
	while (std::getline(input, rawLine))
	{
		const auto line = TrimAsciiView(rawLine);
		if (activeTexture)
		{
			if (StartsWith(line, "RelativeFilename:"))
				activeTexture->relativeFilename = ParseFbxAsciiStringProperty(line);
			else if (StartsWith(line, "FileName:") || StartsWith(line, "Filename:"))
				activeTexture->filename = ParseFbxAsciiStringProperty(line);

			textureBraceDepth += FbxAsciiBraceDelta(line);
			if (textureBraceDepth <= 0)
			{
				graph.textures[activeTexture->id] = std::move(*activeTexture);
				activeTexture.reset();
			}
			continue;
		}

		FbxTexture texture;
		if (ParseFbxAsciiObjectHeader(line, "Texture:", texture.id, texture.name))
		{
			activeTexture = std::move(texture);
			textureBraceDepth = FbxAsciiBraceDelta(line);
			continue;
		}

		uint64_t materialId = 0u;
		std::string materialName;
		if (ParseFbxAsciiObjectHeader(line, "Material:", materialId, materialName))
		{
			graph.materialNames.emplace(materialId, std::move(materialName));
			continue;
		}

		if (StartsWith(line, "C:"))
		{
			const auto fields = SplitFbxAsciiFields(line.substr(2u));
			if (fields.size() < 3u || UnquoteFbxAscii(fields[0]) != "OP")
				continue;
			const auto sourceId = ParseFbxAsciiId(fields[1]);
			const auto destinationId = ParseFbxAsciiId(fields[2]);
			if (!sourceId || !destinationId)
				continue;
			graph.connections.push_back({
				*sourceId,
				*destinationId,
				fields.size() >= 4u ? UnquoteFbxAscii(fields[3]) : std::string{}
			});
		}
	}

	return !graph.textures.empty() && !graph.materialNames.empty() && !graph.connections.empty();
}

struct FbxBinaryProperty
{
	std::optional<uint64_t> integer;
	std::string text;
};

struct FbxBinaryNodeHeader
{
	uint64_t endOffset = 0u;
	uint64_t propertyCount = 0u;
	uint64_t propertyEnd = 0u;
	std::string name;
};

enum class FbxBinaryNodeResult
{
	Node,
	NullRecord,
	Error
};

class FbxBinaryReader
{
public:
	explicit FbxBinaryReader(const std::filesystem::path& sourcePath)
		: m_input(sourcePath, std::ios::binary)
	{
		if (!m_input)
			return;
		m_input.seekg(0, std::ios::end);
		const auto end = m_input.tellg();
		if (end < 0)
			return;
		m_size = static_cast<uint64_t>(end);
		m_input.seekg(0, std::ios::beg);
	}

	bool Read(FbxMaterialGraph& graph)
	{
		constexpr std::array<unsigned char, 23u> signature = {
			'K', 'a', 'y', 'd', 'a', 'r', 'a', ' ', 'F', 'B', 'X', ' ', 'B', 'i', 'n', 'a', 'r', 'y',
			' ', ' ', 0u, 0x1au, 0u
		};
		std::array<unsigned char, signature.size()> header = {};
		if (!ReadBytes(header.data(), header.size()) || header != signature)
			return false;

		uint32_t version = 0u;
		if (!ReadUint32(version))
			return false;
		m_wideOffsets = version >= 7500u;

		while (Position() < m_size)
		{
			FbxBinaryNodeHeader node;
			const auto result = ReadNodeHeader(m_size, node);
			if (result == FbxBinaryNodeResult::NullRecord)
				break;
			if (result == FbxBinaryNodeResult::Error)
				return false;

			if (!Seek(node.propertyEnd))
				return false;
			if (node.name == "Objects")
			{
				if (!ReadObjects(node.endOffset, graph))
					return false;
			}
			else if (node.name == "Connections")
			{
				if (!ReadConnections(node.endOffset, graph))
					return false;
			}
			else if (!Seek(node.endOffset))
			{
				return false;
			}
		}

		return !graph.textures.empty() && !graph.materialNames.empty() && !graph.connections.empty();
	}

private:
	static constexpr uint32_t kMaximumStringLength = 1024u * 1024u;

	uint64_t Position()
	{
		const auto position = m_input.tellg();
		return position < 0 ? m_size + 1u : static_cast<uint64_t>(position);
	}

	bool Seek(const uint64_t position)
	{
		if (position > m_size)
			return false;
		m_input.clear();
		m_input.seekg(static_cast<std::streamoff>(position), std::ios::beg);
		return static_cast<bool>(m_input);
	}

	bool ReadBytes(void* destination, const size_t size)
	{
		const auto position = Position();
		if (position > m_size || size > m_size - position)
			return false;
		m_input.read(static_cast<char*>(destination), static_cast<std::streamsize>(size));
		return static_cast<size_t>(m_input.gcount()) == size;
	}

	bool ReadBytes(void* destination, const size_t size, const uint64_t boundary)
	{
		const auto position = Position();
		if (boundary > m_size || position > boundary || size > boundary - position)
			return false;
		m_input.read(static_cast<char*>(destination), static_cast<std::streamsize>(size));
		return static_cast<size_t>(m_input.gcount()) == size;
	}

	bool ReadUint8(uint8_t& value)
	{
		return ReadBytes(&value, sizeof(value));
	}

	bool ReadUint8(uint8_t& value, const uint64_t boundary)
	{
		return ReadBytes(&value, sizeof(value), boundary);
	}

	bool ReadUint16(uint16_t& value)
	{
		std::array<unsigned char, 2u> bytes = {};
		if (!ReadBytes(bytes.data(), bytes.size()))
			return false;
		value = static_cast<uint16_t>(bytes[0]) |
			(static_cast<uint16_t>(bytes[1]) << 8u);
		return true;
	}

	bool ReadUint16(uint16_t& value, const uint64_t boundary)
	{
		std::array<unsigned char, 2u> bytes = {};
		if (!ReadBytes(bytes.data(), bytes.size(), boundary))
			return false;
		value = static_cast<uint16_t>(bytes[0]) |
			(static_cast<uint16_t>(bytes[1]) << 8u);
		return true;
	}

	bool ReadUint32(uint32_t& value)
	{
		std::array<unsigned char, 4u> bytes = {};
		if (!ReadBytes(bytes.data(), bytes.size()))
			return false;
		value = static_cast<uint32_t>(bytes[0]) |
			(static_cast<uint32_t>(bytes[1]) << 8u) |
			(static_cast<uint32_t>(bytes[2]) << 16u) |
			(static_cast<uint32_t>(bytes[3]) << 24u);
		return true;
	}

	bool ReadUint32(uint32_t& value, const uint64_t boundary)
	{
		std::array<unsigned char, 4u> bytes = {};
		if (!ReadBytes(bytes.data(), bytes.size(), boundary))
			return false;
		value = static_cast<uint32_t>(bytes[0]) |
			(static_cast<uint32_t>(bytes[1]) << 8u) |
			(static_cast<uint32_t>(bytes[2]) << 16u) |
			(static_cast<uint32_t>(bytes[3]) << 24u);
		return true;
	}

	bool ReadUint64(uint64_t& value)
	{
		std::array<unsigned char, 8u> bytes = {};
		if (!ReadBytes(bytes.data(), bytes.size()))
			return false;
		value = 0u;
		for (size_t index = 0u; index < bytes.size(); ++index)
			value |= static_cast<uint64_t>(bytes[index]) << (index * 8u);
		return true;
	}

	bool ReadUint64(uint64_t& value, const uint64_t boundary)
	{
		std::array<unsigned char, 8u> bytes = {};
		if (!ReadBytes(bytes.data(), bytes.size(), boundary))
			return false;
		value = 0u;
		for (size_t index = 0u; index < bytes.size(); ++index)
			value |= static_cast<uint64_t>(bytes[index]) << (index * 8u);
		return true;
	}

	bool ReadString(const uint32_t length, std::string& value)
	{
		const auto position = Position();
		if (position > m_size || length > m_size - position)
			return false;
		value.resize(length);
		return length == 0u || ReadBytes(value.data(), length);
	}

	bool ReadPropertyString(const uint32_t length, std::string& value, const uint64_t propertyEnd)
	{
		if (length > kMaximumStringLength)
			return false;
		const auto position = Position();
		if (position > propertyEnd || length > propertyEnd - position)
			return false;
		value.resize(length);
		return length == 0u || ReadBytes(value.data(), length, propertyEnd);
	}

	FbxBinaryNodeResult ReadNodeHeader(const uint64_t parentEnd, FbxBinaryNodeHeader& node)
	{
		const auto start = Position();
		const uint64_t headerSize = m_wideOffsets ? 25u : 13u;
		if (start > parentEnd || headerSize > parentEnd - start)
			return FbxBinaryNodeResult::Error;

		uint64_t propertyListLength = 0u;
		uint8_t nameLength = 0u;
		if (m_wideOffsets)
		{
			if (!ReadUint64(node.endOffset) ||
				!ReadUint64(node.propertyCount) ||
				!ReadUint64(propertyListLength) ||
				!ReadUint8(nameLength))
				return FbxBinaryNodeResult::Error;
		}
		else
		{
			uint32_t endOffset = 0u;
			uint32_t propertyCount = 0u;
			uint32_t narrowPropertyListLength = 0u;
			if (!ReadUint32(endOffset) ||
				!ReadUint32(propertyCount) ||
				!ReadUint32(narrowPropertyListLength) ||
				!ReadUint8(nameLength))
				return FbxBinaryNodeResult::Error;
			node.endOffset = endOffset;
			node.propertyCount = propertyCount;
			propertyListLength = narrowPropertyListLength;
		}

		if (node.endOffset == 0u)
			return FbxBinaryNodeResult::NullRecord;
		if (node.endOffset <= start || node.endOffset > parentEnd || nameLength > node.endOffset - Position())
			return FbxBinaryNodeResult::Error;
		if (!ReadString(nameLength, node.name))
			return FbxBinaryNodeResult::Error;
		const auto propertyStart = Position();
		if (propertyStart > node.endOffset || propertyListLength > node.endOffset - propertyStart)
			return FbxBinaryNodeResult::Error;
		node.propertyEnd = propertyStart + propertyListLength;
		return FbxBinaryNodeResult::Node;
	}

	bool ReadProperty(const uint64_t propertyEnd, FbxBinaryProperty& property)
	{
		uint8_t type = 0u;
		if (!ReadUint8(type, propertyEnd))
			return false;

		switch (static_cast<char>(type))
		{
		case 'Y':
		{
			uint16_t value = 0u;
			if (!ReadUint16(value, propertyEnd))
				return false;
			property.integer = static_cast<uint64_t>(static_cast<int16_t>(value));
			return true;
		}
		case 'C':
		{
			uint8_t value = 0u;
			return ReadUint8(value, propertyEnd);
		}
		case 'I':
		{
			uint32_t value = 0u;
			if (!ReadUint32(value, propertyEnd))
				return false;
			property.integer = static_cast<uint64_t>(static_cast<int32_t>(value));
			return true;
		}
		case 'L':
		{
			uint64_t value = 0u;
			if (!ReadUint64(value, propertyEnd))
				return false;
			property.integer = static_cast<uint64_t>(static_cast<int64_t>(value));
			return true;
		}
		case 'F':
		{
			uint32_t ignored = 0u;
			return ReadUint32(ignored, propertyEnd);
		}
		case 'D':
		{
			uint64_t ignored = 0u;
			return ReadUint64(ignored, propertyEnd);
		}
		case 'S':
		case 'R':
		{
			uint32_t length = 0u;
			if (!ReadUint32(length, propertyEnd))
				return false;
			if (type == static_cast<uint8_t>('S'))
				return ReadPropertyString(length, property.text, propertyEnd);
			const auto position = Position();
			if (position > propertyEnd || length > propertyEnd - position)
				return false;
			return Seek(position + length);
		}
		case 'f':
		case 'd':
		case 'l':
		case 'i':
		case 'b':
		case 'c':
		{
			uint32_t arrayLength = 0u;
			uint32_t encoding = 0u;
			uint32_t compressedLength = 0u;
			if (!ReadUint32(arrayLength, propertyEnd) ||
				!ReadUint32(encoding, propertyEnd) ||
				!ReadUint32(compressedLength, propertyEnd))
				return false;
			(void)arrayLength;
			(void)encoding;
			const auto position = Position();
			if (position > propertyEnd || compressedLength > propertyEnd - position)
				return false;
			return Seek(position + compressedLength);
		}
		default:
			return false;
		}
	}

	bool ReadProperties(
		const FbxBinaryNodeHeader& node,
		const size_t maximumCount,
		std::vector<FbxBinaryProperty>& properties)
	{
		const auto count = static_cast<size_t>(std::min<uint64_t>(node.propertyCount, maximumCount));
		properties.reserve(count);
		for (size_t index = 0u; index < count; ++index)
		{
			FbxBinaryProperty property;
			if (!ReadProperty(node.propertyEnd, property))
				return false;
			properties.push_back(std::move(property));
		}
		return Seek(node.propertyEnd);
	}

	bool ReadTextureChildren(const uint64_t parentEnd, const uint64_t textureId, FbxMaterialGraph& graph)
	{
		while (Position() < parentEnd)
		{
			FbxBinaryNodeHeader child;
			const auto result = ReadNodeHeader(parentEnd, child);
			if (result == FbxBinaryNodeResult::NullRecord)
				break;
			if (result == FbxBinaryNodeResult::Error)
				return false;

			if (child.name == "RelativeFilename" || child.name == "FileName" || child.name == "Filename")
			{
				std::vector<FbxBinaryProperty> properties;
				if (!ReadProperties(child, 1u, properties))
					return false;
				if (!properties.empty())
				{
					auto& texture = graph.textures[textureId];
					if (child.name == "RelativeFilename")
						texture.relativeFilename = properties.front().text;
					else
						texture.filename = properties.front().text;
				}
			}
			if (!Seek(child.endOffset))
				return false;
		}
		return Seek(parentEnd);
	}

	bool ReadObjects(const uint64_t parentEnd, FbxMaterialGraph& graph)
	{
		while (Position() < parentEnd)
		{
			FbxBinaryNodeHeader child;
			const auto result = ReadNodeHeader(parentEnd, child);
			if (result == FbxBinaryNodeResult::NullRecord)
				break;
			if (result == FbxBinaryNodeResult::Error)
				return false;

			if (child.name == "Material" || child.name == "Texture")
			{
				std::vector<FbxBinaryProperty> properties;
				if (!ReadProperties(child, 2u, properties))
					return false;
				if (properties.size() >= 2u && properties[0].integer)
				{
					const auto id = *properties[0].integer;
					if (child.name == "Material")
					{
						graph.materialNames.emplace(id, properties[1].text);
					}
					else
					{
						auto& texture = graph.textures[id];
						texture.id = id;
						texture.name = properties[1].text;
						if (!ReadTextureChildren(child.endOffset, id, graph))
							return false;
						continue;
					}
				}
			}
			if (!Seek(child.endOffset))
				return false;
		}
		return Seek(parentEnd);
	}

	bool ReadConnections(const uint64_t parentEnd, FbxMaterialGraph& graph)
	{
		while (Position() < parentEnd)
		{
			FbxBinaryNodeHeader child;
			const auto result = ReadNodeHeader(parentEnd, child);
			if (result == FbxBinaryNodeResult::NullRecord)
				break;
			if (result == FbxBinaryNodeResult::Error)
				return false;

			if (child.name == "C")
			{
				std::vector<FbxBinaryProperty> properties;
				if (!ReadProperties(child, 4u, properties))
					return false;
				if (properties.size() >= 3u &&
					properties[0].text == "OP" &&
					properties[1].integer &&
					properties[2].integer)
				{
					graph.connections.push_back({
						*properties[1].integer,
						*properties[2].integer,
						properties.size() >= 4u ? properties[3].text : std::string{}
					});
				}
			}
			if (!Seek(child.endOffset))
				return false;
		}
		return Seek(parentEnd);
	}

	std::ifstream m_input;
	uint64_t m_size = 0u;
	bool m_wideOffsets = false;
};

bool ReadFbxMaterialGraph(const std::filesystem::path& sourcePath, FbxMaterialGraph& graph)
{
	std::ifstream input(sourcePath, std::ios::binary);
	if (!input)
		return false;
	std::array<char, 18u> header = {};
	input.read(header.data(), static_cast<std::streamsize>(header.size()));
	const bool isBinary = input.gcount() == static_cast<std::streamsize>(header.size()) &&
		std::string_view(header.data(), header.size()) == "Kaydara FBX Binary";
	input.close();

	if (isBinary)
		return FbxBinaryReader(sourcePath).Read(graph);
	return ReadFbxAsciiMaterialGraph(sourcePath, graph);
}

std::string FbxObjectDisplayName(const std::string& name)
{
	const auto separator = name.find("::");
	const auto begin = separator == std::string::npos ? 0u : separator + 2u;
	const auto end = name.find('\0', begin);
	return name.substr(begin, end == std::string::npos ? std::string::npos : end - begin);
}

bool Is3dsMaxBump2dShaderProperty(const std::string& propertyName)
{
	const auto property = std::string_view(propertyName);
	const auto suffix = std::string_view(kFbxShaderPropertySuffix);
	return StartsWith(property, kFbx3dsMaxBump2dConnectionPrefix) &&
		property.size() >= suffix.size() &&
		property.substr(property.size() - suffix.size()) == suffix;
}

void AddUniqueDependency(std::vector<std::string>* dependencies, const std::string& path);
ImportedSceneMaterialChannel* FindChannel(ImportedSceneNamedRecord& material, const std::string& name);
ImportedSceneMaterialChannel& EnsureChannel(ImportedSceneNamedRecord& material, std::string name);
void AddTextureKeyChannel(
	ImportedSceneNamedRecord& material,
	std::string_view channelName,
	std::string textureKey);

ImportedSceneNamedRecord* FindFbxMaterial(
	const FbxMaterialGraph& graph,
	const uint64_t materialId,
	const std::unordered_map<std::string, ImportedSceneNamedRecord*>& materialsByName,
	const std::unordered_set<std::string>& ambiguousMaterialNames,
	const std::filesystem::path& sourcePath)
{
	const auto materialName = graph.materialNames.find(materialId);
	if (materialName == graph.materialNames.end())
		return nullptr;

	const auto targetName = FbxObjectDisplayName(materialName->second);
	if (ambiguousMaterialNames.find(targetName) != ambiguousMaterialNames.end())
	{
		NLS_LOG_WARNING(
			"[AssetImport][Assimp] Skipped FBX bump2d texture recovery for ambiguous material name '" +
			targetName + "' in " + sourcePath.string());
		return nullptr;
	}
	const auto material = materialsByName.find(targetName);
	return material != materialsByName.end() ? material->second : nullptr;
}

// Cheap pre-check: bump2d recovery only acts when nested bumper shader
// connections exist, so a streaming scan for the ai_bump2d connection
// prefix makes the full FBX material-graph reparse unnecessary for
// ordinary FBX files (which may still carry plain bump_map properties).
bool FbxFileContainsBumpMapProperty(const std::filesystem::path& sourcePath)
{
	std::ifstream input(sourcePath, std::ios::binary);
	if (!input)
		return true;
	constexpr std::string_view marker = kFbx3dsMaxBump2dConnectionPrefix;
	std::array<char, 64u * 1024u> buffer {};
	std::string tail;
	while (input)
	{
		input.read(buffer.data(), static_cast<std::streamsize>(buffer.size()));
		const auto read = input.gcount();
		if (read <= 0)
			break;
		std::string chunk = tail;
		chunk.append(buffer.data(), static_cast<size_t>(read));
		if (chunk.find(marker) != std::string::npos)
			return true;
		const size_t keep = marker.size() - 1u;
		tail = chunk.size() > keep ? chunk.substr(chunk.size() - keep) : chunk;
	}
	return false;
}

void RecoverFbxBump2dTextureChains(
	const std::filesystem::path& sourcePath,
	ImportedScene& scene,
	std::vector<std::string>* externalDependencies)
{
	if (!FbxFileContainsBumpMapProperty(sourcePath))
		return;
	FbxMaterialGraph graph;
	if (!ReadFbxMaterialGraph(sourcePath, graph))
		return;

	std::unordered_map<uint64_t, std::vector<const FbxConnection*>> shaderConnectionsByDestination;
	shaderConnectionsByDestination.reserve(graph.connections.size());
	for (const auto& connection : graph.connections)
	{
		if (Is3dsMaxBump2dShaderProperty(connection.propertyName))
			shaderConnectionsByDestination[connection.destinationId].push_back(&connection);
	}

	std::unordered_map<std::string, ImportedSceneNamedRecord*> materialsByName;
	std::unordered_set<std::string> ambiguousMaterialNames;
	materialsByName.reserve(scene.materials.size());
	for (auto& material : scene.materials)
	{
		const auto [found, inserted] = materialsByName.emplace(material.name, &material);
		if (!inserted)
		{
			found->second = nullptr;
			ambiguousMaterialNames.emplace(material.name);
		}
	}

	std::unordered_map<std::string, std::string> textureKeysByUri;
	textureKeysByUri.reserve(scene.textures.size());
	for (const auto& texture : scene.textures)
	{
		if (!texture.uri.empty())
			textureKeysByUri.emplace(texture.uri, texture.sourceKey);
	}

	for (const auto& materialConnection : graph.connections)
	{
		if (materialConnection.propertyName != kFbx3dsMaxBumpMapProperty)
			continue;
		const auto intermediateTexture = graph.textures.find(materialConnection.sourceId);
		if (intermediateTexture == graph.textures.end())
			continue;
		if (!intermediateTexture->second.relativeFilename.empty() || !intermediateTexture->second.filename.empty())
			continue;

		const FbxTexture* fileTexture = nullptr;
		const std::string* uri = nullptr;
		const auto nestedConnections = shaderConnectionsByDestination.find(materialConnection.sourceId);
		if (nestedConnections == shaderConnectionsByDestination.end())
			continue;
		for (const auto* nested : nestedConnections->second)
		{
			const auto candidate = graph.textures.find(nested->sourceId);
			if (candidate == graph.textures.end())
				continue;
			const auto& candidateUri = !candidate->second.relativeFilename.empty()
				? candidate->second.relativeFilename
				: candidate->second.filename;
			if (candidateUri.empty())
				continue;
			fileTexture = &candidate->second;
			uri = &candidateUri;
			break;
		}
		if (!fileTexture || !uri)
			continue;

		auto* material = FindFbxMaterial(
			graph,
			materialConnection.destinationId,
			materialsByName,
			ambiguousMaterialNames,
			sourcePath);
		if (!material)
			continue;
		const bool hasExplicitNormal = std::any_of(
			material->materialChannels.begin(),
			material->materialChannels.end(),
			[](const ImportedSceneMaterialChannel& channel)
			{
				return channel.name == "normal" && !channel.textureKey.empty();
			});
		if (hasExplicitNormal)
			continue;

		auto texture = textureKeysByUri.find(*uri);
		if (texture == textureKeysByUri.end())
		{
			ImportedSceneNamedRecord recoveredTexture;
			recoveredTexture.sourceKey = "parser/fbx/texture/" + std::to_string(fileTexture->id);
			recoveredTexture.name = FbxObjectDisplayName(fileTexture->name);
			recoveredTexture.uri = *uri;
			const auto textureKey = recoveredTexture.sourceKey;
			scene.textures.push_back(std::move(recoveredTexture));
			texture = textureKeysByUri.emplace(*uri, textureKey).first;
		}

		AddTextureKeyChannel(*material, "bump", texture->second);
		AddUniqueDependency(externalDependencies, *uri);
	}
}

std::string MaterialName(const aiMaterial& material, const uint32_t index)
{
	aiString name;
	if (material.Get(AI_MATKEY_NAME, name) == AI_SUCCESS && name.length > 0u)
		return name.C_Str();
	return "Material " + std::to_string(index);
}

std::string MeshName(const aiMesh& mesh, const uint32_t index)
{
	if (mesh.mName.length > 0u)
		return mesh.mName.C_Str();
	return "Mesh " + std::to_string(index);
}

std::string NodeName(const aiNode& node, const uint32_t index)
{
	if (node.mName.length > 0u)
		return node.mName.C_Str();
	return "Node " + std::to_string(index);
}

bool NearlyEqual(const double left, const double right, const double epsilon = kAssimpUnitScaleEpsilon)
{
	return std::fabs(left - right) <= epsilon;
}

bool IsFiniteVector(const aiVector3D& value)
{
	return std::isfinite(value.x) && std::isfinite(value.y) && std::isfinite(value.z);
}

float LengthSquared(const aiVector3D& value)
{
	return value.x * value.x + value.y * value.y + value.z * value.z;
}

aiVector3D NormalizeDirection(const aiVector3D& value)
{
	if (!IsFiniteVector(value))
		return {};

	const float lengthSquared = LengthSquared(value);
	if (!std::isfinite(lengthSquared) || lengthSquared <= kAssimpDirectionLengthEpsilon)
		return {};

	const float inverseLength = 1.0f / std::sqrt(lengthSquared);
	return {value.x * inverseLength, value.y * inverseLength, value.z * inverseLength};
}

aiVector3D TransformLinearDirection(const aiMatrix4x4& matrix, const aiVector3D& direction)
{
	return {
		matrix.a1 * direction.x + matrix.a2 * direction.y + matrix.a3 * direction.z,
		matrix.b1 * direction.x + matrix.b2 * direction.y + matrix.b3 * direction.z,
		matrix.c1 * direction.x + matrix.c2 * direction.y + matrix.c3 * direction.z
	};
}

aiMatrix4x4 LinearOnlyMatrix(aiMatrix4x4 matrix)
{
	matrix.a4 = 0.0f;
	matrix.b4 = 0.0f;
	matrix.c4 = 0.0f;
	matrix.d1 = 0.0f;
	matrix.d2 = 0.0f;
	matrix.d3 = 0.0f;
	matrix.d4 = 1.0f;
	return matrix;
}

AssimpDirectionTransforms BuildDirectionTransforms(const aiMatrix4x4& matrix)
{
	AssimpDirectionTransforms transforms;
	transforms.linear = LinearOnlyMatrix(matrix);
	transforms.normal = transforms.linear;
	transforms.normal.Inverse();
	transforms.normal.Transpose();
	return transforms;
}

bool ShouldCopyDirectionStreams(const aiMatrix4x4& matrix)
{
	const bool diagonalOnly =
		NearlyEqual(matrix.a2, 0.0) &&
		NearlyEqual(matrix.a3, 0.0) &&
		NearlyEqual(matrix.b1, 0.0) &&
		NearlyEqual(matrix.b3, 0.0) &&
		NearlyEqual(matrix.c1, 0.0) &&
		NearlyEqual(matrix.c2, 0.0);
	if (!diagonalOnly)
		return false;

	const double x = matrix.a1;
	const double y = matrix.b2;
	const double z = matrix.c3;
	return x > 0.0 &&
		NearlyEqual(x, y) &&
		NearlyEqual(x, z);
}

aiVector3D TransformDirection(const AssimpDirectionTransforms& transforms, const aiVector3D& direction)
{
	const auto sourceDirection = NormalizeDirection(direction);
	if (!IsFiniteVector(sourceDirection) || LengthSquared(sourceDirection) <= kAssimpDirectionLengthEpsilon)
		return {};

	const auto transformed = NormalizeDirection(TransformLinearDirection(transforms.linear, sourceDirection));
	if (LengthSquared(transformed) > kAssimpDirectionLengthEpsilon)
		return transformed;

	return sourceDirection;
}

aiVector3D TransformNormalDirection(const AssimpDirectionTransforms& transforms, const aiVector3D& normal)
{
	const auto sourceNormal = NormalizeDirection(normal);
	if (!IsFiniteVector(sourceNormal) || LengthSquared(sourceNormal) <= kAssimpDirectionLengthEpsilon)
		return {};

	auto transformed = NormalizeDirection(TransformLinearDirection(transforms.normal, sourceNormal));
	if (LengthSquared(transformed) > kAssimpDirectionLengthEpsilon)
		return transformed;

	return TransformDirection(transforms, sourceNormal);
}

void AddUniqueDependency(std::vector<std::string>* dependencies, const std::string& path)
{
	if (!dependencies || path.empty())
		return;

	if (std::find(dependencies->begin(), dependencies->end(), path) == dependencies->end())
		dependencies->push_back(path);
}

void AddTextureDependencies(
	const aiMaterial& material,
	const AssimpTextureSlot slot,
	std::vector<std::string>* externalDependencies)
{
	if (!externalDependencies)
		return;

	for (uint32_t textureIndex = 0u; textureIndex < material.GetTextureCount(slot.type); ++textureIndex)
	{
		aiString texturePath;
		if (material.GetTexture(slot.type, textureIndex, &texturePath) == AI_SUCCESS)
			AddUniqueDependency(externalDependencies, AiStringToStdString(texturePath));
	}
}

bool TryGetRawTexturePath(
	const aiMaterial& material,
	const char* propertyName,
	aiString& texturePath)
{
	if (material.Get((std::string("$raw.") + propertyName + "|file").c_str(), aiTextureType_UNKNOWN, 0, texturePath) == AI_SUCCESS)
		return true;
	return material.Get((std::string(propertyName) + "|file").c_str(), aiTextureType_UNKNOWN, 0, texturePath) == AI_SUCCESS;
}

void AddRawTextureDependency(
	const aiMaterial& material,
	const AssimpRawTextureSlot slot,
	std::vector<std::string>* externalDependencies)
{
	if (!externalDependencies)
		return;

	aiString texturePath;
	if (TryGetRawTexturePath(material, slot.propertyName, texturePath))
		AddUniqueDependency(externalDependencies, AiStringToStdString(texturePath));
}

ImportedSceneMaterialChannel* FindChannel(
	ImportedSceneNamedRecord& material,
	const std::string& name)
{
	const auto found = std::find_if(
		material.materialChannels.begin(),
		material.materialChannels.end(),
		[&name](const ImportedSceneMaterialChannel& channel)
		{
			return channel.name == name;
		});
	return found != material.materialChannels.end() ? &*found : nullptr;
}

ImportedSceneMaterialChannel& EnsureChannel(
	ImportedSceneNamedRecord& material,
	std::string name)
{
	if (auto* existing = FindChannel(material, name))
		return *existing;

	material.materialChannels.push_back({std::move(name), {}, {}, false, 0.0});
	return material.materialChannels.back();
}

std::string RegisterTexture(
	ImportedScene& scene,
	std::unordered_map<std::string, std::string>& textureKeysByUri,
	const aiString& texturePath)
{
	const auto uri = AiStringToStdString(texturePath);
	if (uri.empty())
		return {};

	const auto found = textureKeysByUri.find(uri);
	if (found != textureKeysByUri.end())
		return found->second;

	const auto key = IndexedKey("parser/texture", static_cast<uint32_t>(textureKeysByUri.size()));
	textureKeysByUri.emplace(uri, key);

	ImportedSceneNamedRecord texture;
	texture.sourceKey = key;
	texture.name = std::filesystem::path(uri).filename().generic_string();
	texture.uri = uri;
	texture.embedded = uri.rfind("data:", 0u) == 0u ||
		(!uri.empty() && uri.front() == '*');
	if (texture.embedded && texture.name.empty())
		texture.name = "embedded_texture";
	scene.textures.push_back(std::move(texture));
	return key;
}

bool ChannelBindsTextureKey(
	const ImportedSceneNamedRecord& material,
	const std::string_view channelName,
	const std::string& textureKey)
{
	return !textureKey.empty() && std::any_of(
		material.materialChannels.begin(),
		material.materialChannels.end(),
		[channelName, &textureKey](const ImportedSceneMaterialChannel& channel)
		{
			return channel.name == channelName && channel.textureKey == textureKey;
		});
}

void AddTextureKeyChannel(
	ImportedSceneNamedRecord& material,
	const std::string_view channelName,
	std::string textureKey)
{
	if (textureKey.empty() || ChannelBindsTextureKey(material, channelName, textureKey))
		return;

	auto& channel = EnsureChannel(material, std::string(channelName));
	if (channel.textureKey.empty())
	{
		channel.textureKey = std::move(textureKey);
		return;
	}

	ImportedSceneMaterialChannel extraChannel;
	extraChannel.name = channelName;
	extraChannel.textureKey = std::move(textureKey);
	material.materialChannels.push_back(std::move(extraChannel));
}

void AddTexturePathChannel(
	ImportedScene& scene,
	ImportedSceneNamedRecord& material,
	std::unordered_map<std::string, std::string>& textureKeysByUri,
	std::vector<std::string>* externalDependencies,
	const std::string_view channelName,
	const aiString& texturePath)
{
	const auto uri = AiStringToStdString(texturePath);
	if (uri.empty())
		return;
	AddUniqueDependency(externalDependencies, uri);
	AddTextureKeyChannel(material, channelName, RegisterTexture(scene, textureKeysByUri, texturePath));
}

void AddTextureChannel(
	const aiMaterial& source,
	ImportedScene& scene,
	ImportedSceneNamedRecord& material,
	std::unordered_map<std::string, std::string>& textureKeysByUri,
	std::vector<std::string>* externalDependencies,
	const AssimpTextureSlot slot)
{
	for (uint32_t textureIndex = 0u; textureIndex < source.GetTextureCount(slot.type); ++textureIndex)
	{
		aiString texturePath;
		if (source.GetTexture(slot.type, textureIndex, &texturePath) != AI_SUCCESS)
			continue;

		AddTexturePathChannel(
			scene,
			material,
			textureKeysByUri,
			externalDependencies,
			slot.channelName,
			texturePath);
	}
}

void AddRawTextureChannel(
	const aiMaterial& source,
	ImportedScene& scene,
	ImportedSceneNamedRecord& material,
	std::unordered_map<std::string, std::string>& textureKeysByUri,
	std::vector<std::string>* externalDependencies,
	const AssimpRawTextureSlot slot)
{
	aiString texturePath;
	if (!TryGetRawTexturePath(source, slot.propertyName, texturePath))
		return;

	AddTexturePathChannel(
		scene,
		material,
		textureKeysByUri,
		externalDependencies,
		slot.channelName,
		texturePath);
}

bool AddColorChannel(
	const aiMaterial& source,
	ImportedSceneNamedRecord& material,
	const char* name,
	const char* key,
	const uint32_t type,
	const uint32_t index)
{
	aiColor4D color4;
	if (source.Get(key, type, index, color4) == AI_SUCCESS)
	{
		auto& channel = EnsureChannel(material, name);
		if (channel.values.empty())
			channel.values = {color4.r, color4.g, color4.b, color4.a};
		return true;
	}

	aiColor3D color3;
	if (source.Get(key, type, index, color3) == AI_SUCCESS)
	{
		auto& channel = EnsureChannel(material, name);
		if (channel.values.empty())
			channel.values = {color3.r, color3.g, color3.b};
		return true;
	}

	return false;
}

void AddScalarChannel(
	const aiMaterial& source,
	ImportedSceneNamedRecord& material,
	const char* name,
	const char* key,
	const uint32_t type,
	const uint32_t index)
{
	ai_real value = 0.0f;
	if (source.Get(key, type, index, value) == AI_SUCCESS)
	{
		auto& channel = EnsureChannel(material, name);
		channel.hasScalar = true;
		channel.scalar = static_cast<double>(value);
	}
}

void AddIntScalarChannel(
	const aiMaterial& source,
	ImportedSceneNamedRecord& material,
	const char* name,
	const char* key,
	const uint32_t type,
	const uint32_t index)
{
	int value = 0;
	if (source.Get(key, type, index, value) == AI_SUCCESS)
	{
		auto& channel = EnsureChannel(material, name);
		channel.hasScalar = true;
		channel.scalar = static_cast<double>(value);
	}
}

void ApplyNodeTransform(const aiMatrix4x4& transform, ImportedSceneNode& record)
{
	aiVector3D scaling;
	aiQuaternion rotation;
	aiVector3D position;
    transform.Decompose(scaling, rotation, position);

    record.translation = {position.x, position.y, position.z};
	record.rotation = {rotation.x, rotation.y, rotation.z, rotation.w};
	record.scale = {scaling.x, scaling.y, scaling.z};
}

bool IsUniformPositiveUnitScale(const ImportedSceneNode& record)
{
	if (record.scale.size() != 3u)
		return false;

	const double x = record.scale[0];
	const double y = record.scale[1];
	const double z = record.scale[2];
	return x > 0.0 &&
		y > 0.0 &&
		z > 0.0 &&
		NearlyEqual(x, y) &&
		NearlyEqual(x, z) &&
		!NearlyEqual(x, 1.0);
}

bool IsAssimpFbxSyntheticRootUnitScale(
	const aiNode& node,
	const std::string& parentKey,
	const ImportedSceneNode& record,
	const SceneModelSourceFormat sourceFormat)
{
	if (sourceFormat != SceneModelSourceFormat::Fbx)
		return false;

	if (!parentKey.empty() || node.mParent || node.mNumMeshes != 0u)
		return false;

	return record.name == "RootNode" && IsUniformPositiveUnitScale(record);
}

const std::vector<AssimpTextureSlot>& MaterialTextureSlots()
{
	static const std::vector<AssimpTextureSlot> slots = {
		{aiTextureType_BASE_COLOR, "diffuse"},
		{aiTextureType_DIFFUSE, "diffuse"},
		{aiTextureType_NORMALS, "normal"},
		{aiTextureType_NORMAL_CAMERA, "normal"},
		{aiTextureType_HEIGHT, "bump"},
		{aiTextureType_DISPLACEMENT, "bump"},
		{aiTextureType_DIFFUSE_ROUGHNESS, "roughness"},
		{aiTextureType_SHININESS, "shininess"},
		{aiTextureType_METALNESS, "metallic"},
		{aiTextureType_OPACITY, "opacity"},
		{aiTextureType_LIGHTMAP, "occlusion"},
		{aiTextureType_AMBIENT_OCCLUSION, "occlusion"},
		{aiTextureType_EMISSIVE, "emissive"},
		{aiTextureType_EMISSION_COLOR, "emissive"},
		{aiTextureType_SPECULAR, "specular"},
		{aiTextureType_AMBIENT, "ambient"},
		{aiTextureType_REFLECTION, "reflection"}
	};
	return slots;
}

const std::vector<AssimpRawTextureSlot>& RawFbxCompatibilityTextureSlots()
{
	static const std::vector<AssimpRawTextureSlot> slots = {
		{"3dsMax|Parameters|transparency_map", "opacity"},
		{"3dsMax|Parameters|cutout_map", "opacity"},
		{kFbx3dsMaxBumpMapProperty, "bump"},
		{"3dsMax|Parameters|normalCamera", "normal"},
		{"3dsMax|main|norm_map", "normal"},
		{"Maya|normalCamera", "normal"},
		{"Maya|TEX_normal_map", "normal"}
	};
	return slots;
}

void BuildMaterials(
	const aiScene* source,
	const SceneModelSourceFormat sourceFormat,
	ImportedScene& scene,
	std::vector<std::string>& materialNames,
	std::vector<std::string>* externalDependencies)
{
	std::unordered_map<std::string, std::string> textureKeysByUri;
	for (uint32_t index = 0u; index < source->mNumMaterials; ++index)
	{
		const aiMaterial* material = source->mMaterials[index];
		if (!material)
			continue;

		ImportedSceneNamedRecord record;
		record.sourceKey = IndexedKey("parser/material", index);
		record.name = MaterialName(*material, index);
		materialNames.push_back(record.name);

		if (!AddColorChannel(*material, record, "diffuse", AI_MATKEY_COLOR_DIFFUSE))
			AddColorChannel(*material, record, "diffuse", AI_MATKEY_BASE_COLOR);
		AddColorChannel(*material, record, "emissive", AI_MATKEY_COLOR_EMISSIVE);
		AddColorChannel(*material, record, "specular", AI_MATKEY_COLOR_SPECULAR);
		AddScalarChannel(*material, record, "roughness", AI_MATKEY_ROUGHNESS_FACTOR);
		AddScalarChannel(*material, record, "metallic", AI_MATKEY_METALLIC_FACTOR);
		AddScalarChannel(*material, record, "opacity", AI_MATKEY_OPACITY);
		AddScalarChannel(*material, record, "shininess", AI_MATKEY_SHININESS);
		AddIntScalarChannel(*material, record, "doubleSided", AI_MATKEY_TWOSIDED);

		if (sourceFormat == SceneModelSourceFormat::Fbx)
		{
			for (const auto slot : RawFbxCompatibilityTextureSlots())
				AddRawTextureChannel(*material, scene, record, textureKeysByUri, externalDependencies, slot);
		}
		for (auto slot : MaterialTextureSlots())
		{
			if (sourceFormat == SceneModelSourceFormat::Fbx && slot.type == aiTextureType_NORMAL_CAMERA)
			{
				// Assimp merges FBX bump and explicit-normal properties into NORMAL_CAMERA.
				// Skip only candidates already consumed by raw FBX properties. Remaining
				// candidates stay conservative bump inputs for shared identity classification.
				for (uint32_t textureIndex = 0u; textureIndex < material->GetTextureCount(slot.type); ++textureIndex)
				{
					aiString texturePath;
					if (material->GetTexture(slot.type, textureIndex, &texturePath) != AI_SUCCESS)
						continue;
					const auto uri = AiStringToStdString(texturePath);
					if (uri.empty())
						continue;
					AddUniqueDependency(externalDependencies, uri);
					const auto textureKey = RegisterTexture(scene, textureKeysByUri, texturePath);
					if (ChannelBindsTextureKey(record, "normal", textureKey) ||
						ChannelBindsTextureKey(record, "bump", textureKey))
						continue;
					AddTextureKeyChannel(record, "bump", textureKey);
				}
				continue;
			}
			AddTextureChannel(*material, scene, record, textureKeysByUri, externalDependencies, slot);
		}

		scene.materials.push_back(std::move(record));
	}
}

struct FbxSourceLayout
{
    std::vector<ParsedMeshData>* geometry = nullptr;
    std::vector<const aiNode*> owners;
    std::unordered_set<const aiNode*> separate;
    bool preserveTransforms = false;

    void IndexBindings(const aiNode& node, const aiScene& source)
    {
        for (unsigned slot = 0; slot < node.mNumMeshes; ++slot)
        {
            const auto index = node.mMeshes[slot];
            const auto& mesh = *source.mMeshes[index];
            preserveTransforms |= mesh.HasBones();
            if (mesh.HasBones() || mesh.mNumAnimMeshes || mesh.mName != source.mMeshes[node.mMeshes[0]]->mName)
                separate.insert(&node);

            auto& owner = owners[index];
            if (!owner)
                owner = &node;
            else if (owner == &node || owner->mNumMeshes != node.mNumMeshes || !std::equal(node.mMeshes, node.mMeshes + node.mNumMeshes, owner->mMeshes))
            {
                separate.insert(owner);
                separate.insert(&node);
            }
        }
        for (unsigned i = 0; i < node.mNumChildren; ++i)
            IndexBindings(*node.mChildren[i], source);
    }

    bool CanGroup(const aiNode& node) const
    {
        if (!geometry || node.mNumMeshes < 2 || separate.contains(&node))
            return false;
        for (unsigned i = 0; i < node.mNumMeshes; ++i)
            if (separate.contains(owners[node.mMeshes[i]]))
                return false;
        return true;
    }
};

bool IsRepresentableTransform(const aiMatrix4x4& matrix)
{
    aiVector3D scale, translation;
    aiQuaternion rotation;
    matrix.Decompose(scale, rotation, translation);
    aiMatrix4x4 t, s;
    aiMatrix4x4::Translation(translation, t);
    aiMatrix4x4::Scaling(scale, s);
    const auto rebuilt = t * aiMatrix4x4(rotation.GetMatrix()) * s;
    for (unsigned row = 0; row < 4; ++row)
        for (unsigned column = 0; column < 4; ++column)
        {
            const auto value = matrix[row][column];
            const auto delta = std::abs(value - rebuilt[row][column]);
            if (!std::isfinite(delta) || delta > 1e-5f * (std::max)(1.0f, std::abs(value)))
                return false;
        }
    return true;
}

void FoldFbxTransformChain(const aiNode*& node, aiMatrix4x4& local, uint32_t& nextNodeIndex)
{
    constexpr std::string_view tag = "_$AssimpFbx$_";
    const std::string_view name = node->mName.C_Str();
    const auto tagStart = name.rfind(tag);
    if (tagStart == std::string_view::npos || !tagStart || !node->mParent || std::string_view(node->mParent->mName.C_Str()).find(tag) != std::string_view::npos)
        return;
    const auto base = name.substr(0, tagStart);
    const auto prefix = name.substr(0, tagStart + tag.size());
    auto* candidate = node;
    aiMatrix4x4 combined;
    uint32_t skipped = 0;
    while (std::string_view(candidate->mName.C_Str()).starts_with(prefix))
    {
        if (candidate->mNumChildren != 1 || candidate->mNumMeshes || candidate->mMetaData)
            return;
        combined *= candidate->mTransformation;
        candidate = candidate->mChildren[0];
        ++skipped;
    }
    if (std::string_view(candidate->mName.C_Str()) != base)
        return;
    combined *= candidate->mTransformation;
    if (!IsRepresentableTransform(combined))
        return;
    node = candidate;
    local = combined;
    nextNodeIndex += skipped;
}

std::string BuildMeshRecord(const aiScene& source, std::span<const unsigned> indices,
                            ImportedScene& scene, const FbxSourceLayout& layout)
{
    const auto first = indices.front();
    const auto key = IndexedKey("parser/mesh", first);
    if (std::any_of(scene.meshes.begin(), scene.meshes.end(), [&](const auto& mesh)
                    { return mesh.sourceKey == key; }))
        return key;

    ImportedSceneNamedRecord record;
    record.sourceKey = key;
    record.name = MeshName(*source.mMeshes[first], first);
    record.primitiveCount = static_cast<uint32_t>(indices.size());
    for (const auto index : indices)
    {
        if (indices.size() > 1u)
            (*layout.geometry)[index].sourceKey = BuildPrimitiveMeshSourceKey(key, record.primitives.size());
        const auto material = source.mMeshes[index]->mMaterialIndex;
        auto& primitive = record.primitives.emplace_back();
        if (material < scene.materials.size())
            primitive.materialKey = IndexedKey("parser/material", material);
    }
    scene.meshes.push_back(std::move(record));
    return key;
}

void BuildNodeRecords(const aiNode* node, const aiScene* source, const std::string& parentKey,
                      ImportedScene& scene, uint32_t& nextNodeIndex, const SceneModelSourceFormat sourceFormat,
                      const FbxSourceLayout& layout)
{
    if (!node)
        return;

    auto local = node->mTransformation;
    if (layout.geometry && !layout.preserveTransforms)
        FoldFbxTransformChain(node, local, nextNodeIndex);

    const auto nodeIndex = nextNodeIndex++;
    const auto nodeKey = IndexedKey("parser/node", nodeIndex);
    ImportedSceneNode record;
    record.sourceKey = nodeKey;
    record.name = NodeName(*node, nodeIndex);
    record.parentKey = parentKey;
    ApplyNodeTransform(local, record);
    if (IsAssimpFbxSyntheticRootUnitScale(*node, parentKey, record, sourceFormat))
        record.scale = {1.0, 1.0, 1.0};
    const std::span<const unsigned> indices(node->mMeshes, node->mNumMeshes);
    const bool split = indices.size() > 1u && !layout.CanGroup(*node);
    if (!indices.empty() && !split)
        record.meshKey = BuildMeshRecord(*source, indices, scene, layout);
    scene.nodes.push_back(std::move(record));

    if (split)
    {
        for (size_t i = 0; i < indices.size(); ++i)
        {
            ImportedSceneNode child;
            child.sourceKey = nodeKey + "/mesh/" + std::to_string(i);
            child.name = NodeName(*node, nodeIndex) + " Mesh " + std::to_string(i);
            child.parentKey = nodeKey;
            child.meshKey = BuildMeshRecord(*source, indices.subspan(i, 1), scene, layout);
            child.rotation = {0.0, 0.0, 0.0, 1.0};
            child.scale = {1.0, 1.0, 1.0};
            scene.nodes.push_back(std::move(child));
        }
    }
    for (unsigned i = 0; i < node->mNumChildren; ++i)
        BuildNodeRecords(node->mChildren[i], source, nodeKey, scene, nextNodeIndex, sourceFormat, layout);
}
}

bool AssimpParser::LoadModel(const std::string & p_fileName, std::vector<Mesh*>& p_meshes, std::vector<std::string>& p_materials, EModelParserFlags p_parserFlags)
{
	p_meshes.clear();
	p_materials.clear();
	m_lastImportedScene = {};
	m_hasImportedSceneData = false;

	Assimp::Importer import;
	ConfigureAssimpImporterForEditorCache(import, p_fileName);
    const aiScene* scene = nullptr;
    {
        std::lock_guard readLock(AssimpReadMutex());
        scene = import.ReadFile(p_fileName, static_cast<unsigned int>(p_parserFlags));
    }

    if (!scene || scene->mFlags & AI_SCENE_FLAGS_INCOMPLETE || !scene->mRootNode)
	{
		NLS_LOG_ERROR("[AssetImport][Assimp] Failed to read " + p_fileName + ": " + import.GetErrorString());
		return false;
	}

	const auto sourceFormat = SourceFormatForPath(p_fileName);
	ProcessMaterials(scene, sourceFormat, p_materials, nullptr);

	std::vector<ParsedMeshData> parsedMeshes;
	aiMatrix4x4 identity;
	ProcessNode(&identity, scene->mRootNode, scene, parsedMeshes);

	for (auto& mesh : parsedMeshes)
		p_meshes.push_back(new Mesh(mesh.vertices, mesh.indices, mesh.materialIndex));

	BuildImportedSceneData(scene, sourceFormat, m_lastImportedScene);
	if (sourceFormat == SceneModelSourceFormat::Fbx)
		RecoverFbxBump2dTextureChains(p_fileName, m_lastImportedScene, nullptr);
	m_hasImportedSceneData = true;

	return true;
}

bool AssimpParser::LoadModelData(
	const std::string& p_fileName,
	std::vector<ParsedMeshData>& p_meshes,
	std::vector<std::string>& p_materials,
	EModelParserFlags p_parserFlags,
	std::vector<std::string>* p_externalDependencies,
	bool p_bakeNodeTransforms,
	const NLS::Animation::ImportSettings& p_animationSettings)
{
	p_meshes.clear();
	p_materials.clear();
	m_lastImportedScene = {};
	m_hasImportedSceneData = false;
	if (p_externalDependencies)
		p_externalDependencies->clear();

    const auto cacheKey = AssimpParseCacheKey(p_fileName, p_parserFlags, p_bakeNodeTransforms, p_animationSettings);
    if (!cacheKey.empty())
    {
        std::lock_guard cacheLock(AssimpParseCacheMutex());
        for (const auto& entry : AssimpParseCacheEntries())
        {
            if (entry.key != cacheKey || (p_externalDependencies && !entry.hadExternalDependencies))
                continue;
            p_meshes = entry.meshes;
            p_materials = entry.materials;
            if (p_externalDependencies)
                *p_externalDependencies = entry.externalDependencies;
            m_lastImportedScene = entry.scene;
            m_hasImportedSceneData = true;
            return true;
        }
    }

    std::vector<std::string> trackedFiles;
    Assimp::Importer import;
    auto* io = new DependencyTrackingIOSystem(p_fileName, p_externalDependencies ? *p_externalDependencies : trackedFiles);
    import.SetIOHandler(io);
    ConfigureAssimpImporterForEditorCache(import, p_fileName, &p_animationSettings);
    const auto readStart = std::chrono::steady_clock::now();
    const aiScene* scene = nullptr;
    {
        std::lock_guard readLock(AssimpReadMutex());
        scene = import.ReadFile(p_fileName, static_cast<unsigned int>(p_parserFlags));
    }
    const auto readElapsed = MillisecondsSince(readStart);

	if (!scene || !scene->mRootNode || ((scene->mFlags & AI_SCENE_FLAGS_INCOMPLETE) && !scene->HasAnimations()))
	{
		NLS_LOG_ERROR("[AssetImport][Assimp] Failed to read " + p_fileName + ": " + import.GetErrorString());
		return false;
	}
	LogAssimpImportTiming(p_fileName, "ReadFile", readElapsed, scene->mNumMeshes, scene->mNumMaterials);

	const auto materialsStart = std::chrono::steady_clock::now();
	const auto sourceFormat = SourceFormatForPath(p_fileName);
	ProcessMaterials(scene, sourceFormat, p_materials, p_externalDependencies);
	LogAssimpImportTiming(
		p_fileName,
		"ProcessMaterials",
		MillisecondsSince(materialsStart),
		scene->mNumMeshes,
		scene->mNumMaterials);

	const auto meshesStart = std::chrono::steady_clock::now();
	if (p_bakeNodeTransforms)
	{
		aiMatrix4x4 identity;
		ProcessNode(&identity, scene->mRootNode, scene, p_meshes);
	}
	else
	{
		ProcessSourceMeshes(scene, p_meshes);
	}
	LogAssimpImportTiming(
		p_fileName,
		"ProcessMeshes",
		MillisecondsSince(meshesStart),
		scene->mNumMeshes,
		scene->mNumMaterials);

	const auto sceneDataStart = std::chrono::steady_clock::now();
    BuildImportedSceneData(scene, sourceFormat, m_lastImportedScene, p_bakeNodeTransforms ? nullptr : &p_meshes);
    LogAssimpImportTiming(
		p_fileName,
		"BuildImportedSceneRecords",
		MillisecondsSince(sceneDataStart),
		scene->mNumMeshes,
		scene->mNumMaterials);
	std::string animationError;
	const auto animationStart = std::chrono::steady_clock::now();
	m_lastImportedScene.animationData = BuildAssimpAnimation(*scene, p_meshes, p_animationSettings, animationError);
	LogAssimpImportTiming(
		p_fileName,
		"BuildAssimpAnimation",
		MillisecondsSince(animationStart),
		scene->mNumMeshes,
		scene->mNumMaterials);
        if(sourceFormat==SceneModelSourceFormat::Fbx&&m_lastImportedScene.animationData)
        {
            const auto& bones=m_lastImportedScene.animationData->skeleton.bones;
            for(size_t i=0;i<bones.size();++i)
            {
                const auto key="parser/node/"+std::to_string(i);
                auto node=std::find_if(m_lastImportedScene.nodes.begin(),m_lastImportedScene.nodes.end(),[&](const auto& n){return n.sourceKey==key;});
                if(node==m_lastImportedScene.nodes.end())continue;
                const auto& ref=bones[i].reference;const auto inverseScale=1./p_animationSettings.globalScale;
                node->translation={ref.translation.x*inverseScale,ref.translation.y*inverseScale,ref.translation.z*inverseScale};
                node->rotation={ref.rotation.x,ref.rotation.y,ref.rotation.z,ref.rotation.w};node->scale={ref.scale.x,ref.scale.y,ref.scale.z};
            }
        }
	if (!animationError.empty())
	{
		NLS_LOG_ERROR(animationError);
		return false;
	}
	if (sourceFormat == SceneModelSourceFormat::Fbx)
	{
		const auto recoverStart = std::chrono::steady_clock::now();
		RecoverFbxBump2dTextureChains(p_fileName, m_lastImportedScene, p_externalDependencies);
		LogAssimpImportTiming(
			p_fileName,
			"RecoverFbxBump2d",
			MillisecondsSince(recoverStart),
			scene->mNumMeshes,
			scene->mNumMaterials);
	}
	m_hasImportedSceneData = true;
	LogAssimpImportTiming(
		p_fileName,
		"BuildImportedSceneData",
		MillisecondsSince(sceneDataStart),
		scene->mNumMeshes,
		scene->mNumMaterials);
	LogAssimpImportTiming(
		p_fileName,
		"LoadModelDataTotal",
		MillisecondsSince(readStart),
		scene->mNumMeshes,
		scene->mNumMaterials);

    if (!cacheKey.empty() && !io->HasExternalFileAccess())
    {
        std::lock_guard cacheLock(AssimpParseCacheMutex());
        auto& entries = AssimpParseCacheEntries();
        AssimpParseCacheEntry entry;
        entry.key = cacheKey;
        entry.hadExternalDependencies = p_externalDependencies != nullptr;
        entry.meshes = p_meshes;
        entry.materials = p_materials;
        if (p_externalDependencies)
            entry.externalDependencies = *p_externalDependencies;
        entry.scene = m_lastImportedScene;
        entries.erase(
            std::remove_if(entries.begin(), entries.end(), [&](const AssimpParseCacheEntry& existing)
                           { return existing.key == cacheKey; }),
            entries.end());
        entries.push_back(std::move(entry));
        while (entries.size() > 2u)
            entries.erase(entries.begin());
    }

    return true;
}

void AssimpParser::ProcessMaterials(
	const aiScene * p_scene,
	const SceneModelSourceFormat p_sourceFormat,
	std::vector<std::string>& p_materials,
	std::vector<std::string>* p_externalDependencies)
{
	for (uint32_t i = 0; i < p_scene->mNumMaterials; ++i)
	{
		aiMaterial* material = p_scene->mMaterials[i];
		if (material)
		{
			aiString name;
			aiGetMaterialString(material, AI_MATKEY_NAME, &name);
			p_materials.push_back(name.C_Str());

			if (p_externalDependencies)
			{
				for (const auto slot : MaterialTextureSlots())
					AddTextureDependencies(*material, slot, p_externalDependencies);
				if (p_sourceFormat == SceneModelSourceFormat::Fbx)
				{
					for (const auto slot : RawFbxCompatibilityTextureSlots())
						AddRawTextureDependency(*material, slot, p_externalDependencies);
				}
			}
		}
	}
}

bool AssimpParser::PopulateImportedSceneData(
	const std::filesystem::path&,
	NLS::Render::SceneModelSourceFormat p_sourceFormat,
	NLS::Render::ImportedScene& p_scene)
{
	if (!m_hasImportedSceneData)
		return false;

	auto scene = m_lastImportedScene;
	scene.sourceAssetId = p_scene.sourceAssetId;
	scene.sceneKey = p_scene.sceneKey;
	scene.importSettings = p_scene.importSettings;
	p_scene = std::move(scene);

	if (p_sourceFormat == NLS::Render::SceneModelSourceFormat::Obj)
	{
		p_scene.diagnostics.push_back({
			"obj-no-skeleton-animation-support",
			"OBJ does not define native skeleton, skin, animation, or morph data."
		});
	}
	return true;
}

#if defined(NLS_ENABLE_TEST_HOOKS) && NLS_ENABLE_TEST_HOOKS
bool AssimpParser::CanReadFbxMaterialGraphForTesting(const std::filesystem::path& p_sourcePath) const
{
	FbxMaterialGraph graph;
	return ReadFbxMaterialGraph(p_sourcePath, graph);
}
#endif

void PopulateEmbeddedTextureBytes(
	const aiScene* source,
	NLS::Render::ImportedScene& scene)
{
	if (source == nullptr)
		return;

	for (auto& texture : scene.textures)
	{
		if (!texture.embedded || texture.uri.empty() || texture.uri.front() != '*')
			continue;

		uint32_t textureIndex = 0u;
		try
		{
			textureIndex = static_cast<uint32_t>(std::stoul(texture.uri.substr(1u)));
		}
		catch (const std::exception&)
		{
			continue;
		}
		if (textureIndex >= source->mNumTextures)
			continue;

		const aiTexture* embedded = source->mTextures[textureIndex];
		if (embedded == nullptr || embedded->pcData == nullptr)
			continue;

		if (embedded->mHeight == 0u)
		{
			const auto* bytes = reinterpret_cast<const uint8_t*>(embedded->pcData);
			texture.embeddedBytes.assign(bytes, bytes + embedded->mWidth);
			texture.embeddedFormat = embedded->achFormatHint;
			texture.embeddedCompressed = true;
			continue;
		}

		texture.embeddedWidth = embedded->mWidth;
		texture.embeddedHeight = embedded->mHeight;
		texture.embeddedFormat = "rgba8";
		texture.embeddedCompressed = false;
		texture.embeddedBytes.resize(
			static_cast<size_t>(embedded->mWidth) *
			static_cast<size_t>(embedded->mHeight) * 4u);
		for (size_t texel = 0u;
			texel < static_cast<size_t>(embedded->mWidth) * embedded->mHeight;
			++texel)
		{
			const auto& sourceTexel = embedded->pcData[texel];
			auto* destination = texture.embeddedBytes.data() + texel * 4u;
			destination[0] = sourceTexel.r;
			destination[1] = sourceTexel.g;
			destination[2] = sourceTexel.b;
			destination[3] = sourceTexel.a;
		}
	}
}

void AssimpParser::BuildImportedSceneData(
    const aiScene* p_scene,
    NLS::Render::SceneModelSourceFormat p_sourceFormat,
    NLS::Render::ImportedScene& p_outScene,
    std::vector<ParsedMeshData>* geometry)
{
    std::vector<std::string> unusedMaterialNames;
    BuildMaterials(p_scene, p_sourceFormat, p_outScene, unusedMaterialNames, nullptr);
	PopulateEmbeddedTextureBytes(p_scene, p_outScene);

    FbxSourceLayout layout;
    if (p_sourceFormat == SceneModelSourceFormat::Fbx && geometry && geometry->size() == p_scene->mNumMeshes)
    {
        layout.geometry = geometry;
        layout.owners.resize(p_scene->mNumMeshes);
        // Assimp animation builds its skeleton from the complete traversal, including pivot nodes.
        layout.preserveTransforms = p_scene->HasAnimations() || p_scene->HasLights() || p_scene->HasCameras();
        layout.IndexBindings(*p_scene->mRootNode, *p_scene);
    }
    uint32_t nextNodeIndex = 0u;
    BuildNodeRecords(p_scene->mRootNode, p_scene, {}, p_outScene, nextNodeIndex, p_sourceFormat, layout);
}

void AssimpParser::ProcessSourceMeshes(const aiScene* p_scene, std::vector<ParsedMeshData>& p_meshes)
{
	if (!p_scene)
		return;

	aiMatrix4x4 identity;
	for (uint32_t meshIndex = 0u; meshIndex < p_scene->mNumMeshes; ++meshIndex)
	{
		aiMesh* mesh = p_scene->mMeshes[meshIndex];
		if (!mesh)
			continue;

		ParsedMeshData parsedMesh;
		parsedMesh.materialIndex = mesh->mMaterialIndex;
		parsedMesh.sourceMeshIndex = meshIndex;
		parsedMesh.sourceKey = IndexedKey("parser/mesh", meshIndex);
		ProcessMesh(&identity, mesh, p_scene, parsedMesh.vertices, parsedMesh.indices);
		p_meshes.push_back(std::move(parsedMesh));
	}
}

void AssimpParser::ProcessNode(void* p_transform, aiNode * p_node, const aiScene * p_scene, std::vector<ParsedMeshData>& p_meshes)
{
	aiMatrix4x4 nodeTransformation = *reinterpret_cast<aiMatrix4x4*>(p_transform) * p_node->mTransformation;

	// Process all the node's meshes (if any)
	for (uint32_t i = 0; i < p_node->mNumMeshes; ++i)
	{
		const auto meshIndex = p_node->mMeshes[i];
		aiMesh* mesh = p_scene->mMeshes[meshIndex];
		ParsedMeshData parsedMesh;
		parsedMesh.materialIndex = mesh->mMaterialIndex;
		parsedMesh.sourceMeshIndex = meshIndex;
		parsedMesh.sourceKey = IndexedKey("parser/mesh", meshIndex);
		ProcessMesh(&nodeTransformation, mesh, p_scene, parsedMesh.vertices, parsedMesh.indices);
		p_meshes.push_back(std::move(parsedMesh));
	}

	// Then do the same for each of its children
	for (uint32_t i = 0; i < p_node->mNumChildren; ++i)
	{
		ProcessNode(&nodeTransformation, p_node->mChildren[i], p_scene, p_meshes);
	}
}

void AssimpParser::ProcessMesh(void* p_transform, aiMesh* p_mesh, const aiScene* p_scene, std::vector<Vertex>& p_outVertices, std::vector<uint32_t>& p_outIndices)
{
	aiMatrix4x4 meshTransformation = *reinterpret_cast<aiMatrix4x4*>(p_transform);
	const bool copyDirectionStreams = ShouldCopyDirectionStreams(meshTransformation);
	AssimpDirectionTransforms directionTransforms{};
	if (!copyDirectionStreams)
		directionTransforms = BuildDirectionTransforms(meshTransformation);
	p_outVertices.reserve(p_outVertices.size() + p_mesh->mNumVertices);
	p_outIndices.reserve(p_outIndices.size() + static_cast<size_t>(p_mesh->mNumFaces) * 3u);

	for (uint32_t i = 0; i < p_mesh->mNumVertices; ++i)
	{
		aiVector3D position		= meshTransformation * p_mesh->mVertices[i];
		aiVector3D normal		= p_mesh->mNormals ? (copyDirectionStreams ? p_mesh->mNormals[i] : TransformNormalDirection(directionTransforms, p_mesh->mNormals[i])) : aiVector3D(0.0f, 0.0f, 0.0f);
		aiVector3D texCoords	= p_mesh->mTextureCoords[0] ? p_mesh->mTextureCoords[0][i] : aiVector3D(0.0f, 0.0f, 0.0f);
		aiVector3D tangent		= p_mesh->mTangents ? (copyDirectionStreams ? p_mesh->mTangents[i] : TransformDirection(directionTransforms, p_mesh->mTangents[i])) : aiVector3D(0.0f, 0.0f, 0.0f);
		aiVector3D bitangent	= p_mesh->mBitangents ? (copyDirectionStreams ? p_mesh->mBitangents[i] : TransformDirection(directionTransforms, p_mesh->mBitangents[i])) : aiVector3D(0.0f, 0.0f, 0.0f);

		p_outVertices.push_back
		(
			{
				position.x,
				position.y,
				position.z,
				texCoords.x,
				texCoords.y,
				normal.x,
				normal.y,
				normal.z,
				tangent.x,
				tangent.y,
				tangent.z,
				bitangent.x,
				bitangent.y,
				bitangent.z
			}
		);
	}

	for (uint32_t faceID = 0; faceID < p_mesh->mNumFaces; ++faceID)
	{
		auto& face = p_mesh->mFaces[faceID];

		for (size_t indexID = 0; indexID < 3; ++indexID)
			p_outIndices.push_back(face.mIndices[indexID]);
	}
}
}
