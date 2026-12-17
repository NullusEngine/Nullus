#pragma once

#include <algorithm>
#include <cstdint>
#include <functional>
#include <cstring>
#include <limits>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include "Assets/SerializedFile.h"
#include "Serialize/BinaryBuffer.h"
#include "Serialize/ObjectGraphDocument.h"

namespace NLS::Engine
{
    class ObjectGraphBinaryCache
    {
    public:
        /// @brief Writes the graph, optionally reporting top-level record extents for a serialized file.
        /// @param document Object graph in document order.
        /// @param index Receives file-local object numbers and byte ranges relative to the graph payload.
        /// @param remap Optional player reference mapping performed as objects are written.
        /// @param remapAsset Optional mapping for asset strings and reflected resource fields.
        /// @return Complete graph bytes.
        static std::vector<uint8_t> Write(
            const ObjectGraphDocument& document,
            std::vector<Core::SerializedObjectInfo>* index = nullptr,
            const std::function<ObjectIdentifier(const ObjectIdentifier&)>& remap = {},
            const std::function<Core::AssetReference(const Core::AssetReference&)>& remapAsset = {})
        {
            if (index)
            {
                index->clear();
                index->reserve(document.objects.size());
            }
            Writer writer(remap, remapAsset);
            writer.WriteBytes(kMagic, sizeof(kMagic));
            writer.WriteU32(kVersion);
            writer.WriteString(document.format);
            writer.WriteI32(document.version);
            writer.WriteGuid(document.documentId);
            writer.WriteObjectId(document.root);
            writer.WriteBool(document.basePrefab.has_value());
            if (document.basePrefab.has_value())
                writer.WriteObjectIdentifier(*document.basePrefab);

            const auto writeObject = [index](Writer& output, const ObjectRecord& object)
            {
                const auto offset = output.bytes.size();
                output.WriteObjectRecord(object);
                if (index)
                    index->push_back({object.localIdentifierInFile, 0u, offset, output.bytes.size() - offset});
            };
            writer.WriteVector(document.objects, writeObject);
            writer.WriteVector(document.overrides, [](Writer& output, const PatchOperation& operation)
            {
                output.WritePatchOperation(operation);
            });
            writer.WriteVector(document.prefabInstances, [](Writer& output, const PrefabInstanceRecord& instance)
            {
                output.WritePrefabInstance(instance);
            });
            return std::move(writer.bytes);
        }

        /// @brief Detects the binary representation of a scene or prefab.
        /// @param bytes Complete payload or its prefix.
        /// @return True when the binary graph signature is present.
        static bool IsBinary(std::span<const uint8_t> bytes)
        {
            return bytes.size() >= sizeof(kMagic) && std::memcmp(bytes.data(), kMagic, sizeof(kMagic)) == 0;
        }

        /// @brief Decodes one range returned by SerializedFileFileStream::ReadObject.
        /// @param bytes Exact bytes of one top-level record.
        /// @return Complete record, or no value if the range is invalid.
        static std::optional<ObjectRecord> ReadRecord(std::span<const uint8_t> bytes)
        {
            Reader reader(bytes.data(), bytes.size());
            ObjectRecord object;
            if (!reader.ReadObjectRecord(object) || !reader.IsComplete())
                return std::nullopt;
            return object;
        }

        /// @brief Decodes a graph and checks legacy inline entries against the actual records.
        /// @param data First byte of the graph payload.
        /// @param size Length of the complete graph in bytes.
        /// @return Decoded document, or no value for unsupported or malformed input.
        static std::optional<ObjectGraphDocument> Read(const uint8_t* data, const size_t size)
        {
            if (data == nullptr && size != 0u)
                return std::nullopt;

            Reader reader(data, size);
            if (!reader.ReadMagic())
                return std::nullopt;

            uint32_t version = 0u;
            if (!reader.ReadU32(version) || version < kMinVersion || version > kLegacyIndexedVersion)
                return std::nullopt;

            ObjectGraphDocument document;
            if (!reader.ReadString(document.format) ||
                !reader.ReadI32(document.version) ||
                !reader.ReadGuid(document.documentId) ||
                !reader.ReadObjectId(document.root))
            {
                return std::nullopt;
            }

            bool hasBasePrefab = false;
            if (!reader.ReadBool(hasBasePrefab))
                return std::nullopt;
            if (hasBasePrefab)
            {
                ObjectIdentifier basePrefab;
                if (!reader.ReadObjectIdentifier(basePrefab) || !basePrefab.IsAsset())
                {
                    return std::nullopt;
                }
                document.basePrefab = std::move(basePrefab);
            }

            // Only legacy v3 payloads carry an inline index. Validate it while decoding the records.
            std::span<const uint8_t> entries;
            if (version == kLegacyIndexedVersion)
            {
                constexpr size_t entrySize = 16u + sizeof(uint64_t) + sizeof(uint32_t);
                uint32_t count = 0u;
                if (!reader.ReadU32(count) || count > reader.Remaining() / entrySize || !reader.ReadSpan(count * entrySize, entries))
                    return std::nullopt;
            }

            Reader legacyIndex(entries.data(), entries.size());
            const auto readObject = [version, &legacyIndex](Reader& input, ObjectRecord& object)
            {
                const auto start = input.Position();
                if (!input.ReadObjectRecord(object))
                    return false;
                if (version != kLegacyIndexedVersion)
                    return true;

                ObjectId id;
                uint64_t offset = 0u;
                uint32_t length = 0u;
                if (!legacyIndex.ReadObjectId(id) || !legacyIndex.ReadU64(offset) || !legacyIndex.ReadU32(length))
                    return false;
                return id == object.id && offset == start && length == input.Position() - start;
            };
            if (!reader.ReadVector(document.objects, readObject) || !legacyIndex.IsComplete())
                return std::nullopt;

            const auto readOverride = [](Reader& input, PatchOperation& operation)
            {
                return input.ReadPatchOperation(operation);
            };
            const auto readInstance = [version](Reader& input, PrefabInstanceRecord& instance)
            {
                return input.ReadPrefabInstance(instance, version);
            };
            if (!reader.ReadVector(document.overrides, readOverride) || !reader.ReadVector(document.prefabInstances, readInstance))
                return std::nullopt;

            if (!reader.IsComplete())
                return std::nullopt;

            return document;
        }

        /// @brief Decodes a complete graph payload.
        /// @param bytes Serialized graph bytes.
        /// @return Decoded document, or no value for unsupported or malformed input.
        static std::optional<ObjectGraphDocument> Read(const std::vector<uint8_t>& bytes)
        {
            return Read(bytes.data(), bytes.size());
        }

    private:
        static constexpr uint8_t kMagic[] = {'N', 'O', 'G', 'C'};
        static constexpr uint32_t kMinVersion = 1u;
        static constexpr uint32_t kVersion = 2u;
        static constexpr uint32_t kLegacyIndexedVersion = 3u;

        class Writer final : public Core::BinaryBufferWriter
        {
        public:
            Writer(const std::function<ObjectIdentifier(const ObjectIdentifier&)>& remap,
                   const std::function<Core::AssetReference(const Core::AssetReference&)>& remapAsset)
                : remap(remap)
                , remapAsset(remapAsset)
            {
            }

            void WriteString(const std::string& value)
            {
                Core::BinaryBufferWriter::WriteString(value);
            }

            void WriteGuid(const NLS::Guid& guid)
            {
                WriteBytes(guid.GetBytes().data(), guid.GetBytes().size());
            }

            void WriteObjectId(const ObjectId& object)
            {
                WriteGuid(object.GetGuid());
            }

            void WriteObjectIdentifier(const ObjectIdentifier& source)
            {
                const auto identifier = remap && source.IsAsset() ? remap(source) : source;
                WriteGuid(identifier.guid);
                WriteI64(identifier.localIdentifierInFile);
                WriteI32(static_cast<int32_t>(identifier.fileType));
                WriteString(identifier.filePath);
            }

            template <typename T, typename Callback>
            void WriteVector(const std::vector<T>& values, Callback callback)
            {
                WriteU32(static_cast<uint32_t>(values.size()));
                for (const auto& value : values)
                    callback(*this, value);
            }

            void WritePropertyValue(const PropertyValue& value, meta::Type type = {}, const meta::AssetReference* layout = nullptr)
            {
                if (const auto* fields = remapAsset ? value.ReferenceLayout(type, layout) : nullptr)
                {
                    const auto source = value.ReadAssetReference(*fields);
                    if (!source.Empty())
                    {
                        WriteMappedReference(value, *fields, remapAsset(source));
                        return;
                    }
                }
                WriteU8(static_cast<uint8_t>(value.GetKind()));
                switch (value.GetKind())
                {
                case PropertyValue::Kind::Null:
                    break;
                case PropertyValue::Kind::Bool:
                    WriteBool(value.GetBool());
                    break;
                case PropertyValue::Kind::Integer:
                    WriteI64(value.GetInteger());
                    break;
                case PropertyValue::Kind::Number:
                    WriteDouble(value.GetNumber());
                    break;
                case PropertyValue::Kind::String:
                    WriteString(value.GetString());
                    break;
                case PropertyValue::Kind::Guid:
                    WriteGuid(value.GetGuid());
                    break;
                case PropertyValue::Kind::OwnedReference:
                    WriteObjectId(value.GetObjectId());
                    break;
                case PropertyValue::Kind::ObjectReference:
                    WriteObjectIdentifier(value.GetObjectReference());
                    break;
                case PropertyValue::Kind::Array:
                    WriteVector(value.GetArray(), [&](Writer& output, const PropertyValue& item)
                                { output.WritePropertyValue(item, type.GetArrayType(), layout); });
                    break;
                case PropertyValue::Kind::Object:
                    WriteU32(static_cast<uint32_t>(value.GetObject().size()));
                    for (const auto& [name, item] : value.GetObject())
                    {
                        WriteString(name);
                        const auto& field = type.GetField(name);
                        WritePropertyValue(item, field.GetType(), field.GetMeta().GetProperty<meta::AssetReference>());
                    }
                    break;
                }
            }

            void WriteMappedReference(const PropertyValue& value, const meta::AssetReference& fields, const Core::AssetReference& target)
            {
                if (target.path.empty() || !target.guid.empty())
                    throw std::invalid_argument("A Player reference requires a serialized file path");
                WriteU8(static_cast<uint8_t>(value.GetKind()));
                if (value.GetKind() == PropertyValue::Kind::String)
                {
                    WriteString(target.subAssetKey.empty() ? target.path : target.Key());
                    return;
                }
                if (fields.pathField.empty())
                    throw std::invalid_argument("Reflected reference has no Player path field");
                const bool hasPath = std::any_of(value.GetObject().begin(), value.GetObject().end(), [&](const auto& field)
                                                 { return field.first == fields.pathField; });
                WriteU32(static_cast<uint32_t>(value.GetObject().size() + !hasPath));
                for (const auto& [name, item] : value.GetObject())
                {
                    WriteString(name);
                    if (name == fields.guidField)
                        WritePropertyValue(PropertyValue::String({}));
                    else if (name == fields.pathField)
                        WritePropertyValue(PropertyValue::String(target.path));
                    else if (name == fields.subAssetField)
                        WritePropertyValue(item.GetKind() == PropertyValue::Kind::Integer ?
                                               PropertyValue::Integer(target.localId) :
                                               PropertyValue::String(target.subAssetKey));
                    else
                        WritePropertyValue(item);
                }
                if (!hasPath)
                {
                    WriteString(fields.pathField);
                    WritePropertyValue(PropertyValue::String(target.path));
                }
            }

            void WriteObjectRecord(const ObjectRecord& object)
            {
                WriteObjectId(object.id);
                WriteString(object.typeName);
                WriteString(object.debugName);
                WriteString(object.debugPath);
                WriteU8(static_cast<uint8_t>(object.state));
                WriteI64(object.localIdentifierInFile);
                const auto type = remapAsset ? meta::Type::GetFromName(object.typeName) : meta::Type{};
                WriteVector(object.properties, [&](Writer& output, const PropertyRecord& property)
                            {
                    output.WriteString(property.name);
                    const auto& field = type.GetField(property.name);
                    output.WritePropertyValue(property.value, field.GetType(), field.GetMeta().GetProperty<meta::AssetReference>()); });
            }

            void WritePatchOperation(const PatchOperation& operation)
            {
                WriteU8(static_cast<uint8_t>(operation.type));
                WriteObjectId(operation.target);
                WriteString(operation.property);
                WritePropertyValue(operation.value);
                WriteObjectId(operation.object);
                WriteU64(static_cast<uint64_t>(operation.index));
                WriteBool(operation.hasIndex);
            }

            void WritePrefabInstance(const PrefabInstanceRecord& instance)
            {
                WriteObjectId(instance.instanceRoot);
                WriteObjectIdentifier(instance.sourcePrefab);
                WriteBool(instance.generatedReadOnly);
                WriteVector(instance.modifications, [](Writer& output, const PatchOperation& operation)
                {
                    output.WritePatchOperation(operation);
                });
                WriteVector(instance.addedObjects, [](Writer& output, const ObjectRecord& object)
                {
                    output.WriteObjectRecord(object);
                });
                WriteVector(instance.correspondence, [](Writer& output, const PrefabInstanceObjectCorrespondence& mapping)
                {
                    output.WriteObjectId(mapping.sourceObject);
                    output.WriteObjectId(mapping.instanceObject);
                });
                WriteVector(instance.addedCorrespondence, [](Writer& output, const PrefabInstanceObjectCorrespondence& mapping)
                {
                    output.WriteObjectId(mapping.sourceObject);
                    output.WriteObjectId(mapping.instanceObject);
                });
            }

        private:
            const std::function<ObjectIdentifier(const ObjectIdentifier&)>& remap;
            const std::function<Core::AssetReference(const Core::AssetReference&)>& remapAsset;
        };

        class Reader final : public Core::BinaryBufferReader
        {
        public:
            Reader(const uint8_t* input, const size_t inputSize)
                : Core::BinaryBufferReader(input, inputSize)
            {
            }

            bool ReadMagic()
            {
                if (Remaining() < sizeof(kMagic))
                    return false;
                uint8_t magic[sizeof(kMagic)] {};
                if (!ReadBytes(magic, sizeof(magic)) ||
                    std::memcmp(magic, kMagic, sizeof(kMagic)) != 0)
                    return false;
                return true;
            }

            bool ReadGuid(NLS::Guid& guid)
            {
                NLS::Guid::Bytes bytes {};
                if (!ReadBytes(bytes.data(), bytes.size()))
                    return false;
                guid = NLS::Guid(bytes);
                return true;
            }

            bool ReadObjectId(ObjectId& object)
            {
                NLS::Guid guid;
                if (!ReadGuid(guid))
                    return false;
                object = ObjectId(guid);
                return true;
            }

            bool ReadObjectIdentifier(ObjectIdentifier& identifier)
            {
                int32_t fileType = 0;
                if (!ReadGuid(identifier.guid) ||
                    !ReadI64(identifier.localIdentifierInFile) ||
                    !ReadI32(fileType) ||
                    !ReadString(identifier.filePath))
                {
                    return false;
                }

                identifier.fileType = static_cast<FileType>(fileType);
                return IsKnownFileType(identifier.fileType) &&
                    IsValidSerializedObjectReference(identifier);
            }

            template <typename T, typename Callback>
            bool ReadVector(std::vector<T>& values, Callback callback)
            {
                uint32_t count = 0u;
                if (!ReadU32(count))
                    return false;
                if (count > kMaxUncheckedCollectionElementCount && count > Remaining())
                    return false;

                values.clear();
                values.reserve(count);
                for (uint32_t index = 0u; index < count; ++index)
                {
                    auto& value = values.emplace_back();
                    if (!callback(*this, value))
                    {
                        values.clear();
                        return false;
                    }
                }
                return true;
            }

            bool ReadPropertyValue(PropertyValue& value)
            {
                uint8_t kindValue = 0u;
                if (!ReadU8(kindValue) || kindValue > static_cast<uint8_t>(PropertyValue::Kind::Object))
                    return false;

                const auto kind = static_cast<PropertyValue::Kind>(kindValue);
                switch (kind)
                {
                case PropertyValue::Kind::Null:
                    value = PropertyValue::Null();
                    return true;
                case PropertyValue::Kind::Bool:
                {
                    bool boolValue = false;
                    if (!ReadBool(boolValue))
                        return false;
                    value = PropertyValue::Bool(boolValue);
                    return true;
                }
                case PropertyValue::Kind::Integer:
                {
                    int64_t integerValue = 0;
                    if (!ReadI64(integerValue))
                        return false;
                    value = PropertyValue::Integer(integerValue);
                    return true;
                }
                case PropertyValue::Kind::Number:
                {
                    double numberValue = 0.0;
                    if (!ReadDouble(numberValue))
                        return false;
                    value = PropertyValue::Number(numberValue);
                    return true;
                }
                case PropertyValue::Kind::String:
                {
                    std::string stringValue;
                    if (!ReadString(stringValue))
                        return false;
                    value = PropertyValue::String(std::move(stringValue));
                    return true;
                }
                case PropertyValue::Kind::Guid:
                {
                    NLS::Guid guidValue;
                    if (!ReadGuid(guidValue))
                        return false;
                    value = PropertyValue::Guid(guidValue);
                    return true;
                }
                case PropertyValue::Kind::OwnedReference:
                {
                    ObjectId objectId;
                    if (!ReadObjectId(objectId))
                        return false;
                    value = PropertyValue::OwnedReference(objectId);
                    return true;
                }
                case PropertyValue::Kind::ObjectReference:
                {
                    ObjectIdentifier reference;
                    if (!ReadObjectIdentifier(reference))
                        return false;
                    value = PropertyValue::ObjectReference(std::move(reference));
                    return true;
                }
                case PropertyValue::Kind::Array:
                {
                    PropertyValue::ArrayValue array;
                    if (!ReadVector(array, [](Reader& input, PropertyValue& item)
                        {
                            return input.ReadPropertyValue(item);
                        }))
                    {
                        return false;
                    }
                    value = PropertyValue::Array(std::move(array));
                    return true;
                }
                case PropertyValue::Kind::Object:
                {
                    uint32_t count = 0u;
                    if (!ReadU32(count))
                        return false;
                    if (count > kMaxUncheckedCollectionElementCount && count > Remaining())
                        return false;
                    PropertyValue::ObjectValue object;
                    object.reserve(count);
                    for (uint32_t index = 0u; index < count; ++index)
                    {
                        auto& [name, item] = object.emplace_back();
                        if (!ReadString(name) || !ReadPropertyValue(item))
                        {
                            object.clear();
                            return false;
                        }
                    }
                    value = PropertyValue::Object(std::move(object));
                    return true;
                }
                }
                return false;
            }

            bool ReadPropertyRecord(PropertyRecord& property)
            {
                return ReadString(property.name) &&
                    ReadPropertyValue(property.value);
            }

            bool ReadObjectRecord(ObjectRecord& object)
            {
                uint8_t state = 0u;
                if (!ReadObjectId(object.id) ||
                    !ReadString(object.typeName) ||
                    !ReadString(object.debugName) ||
                    !ReadString(object.debugPath) ||
                    !ReadU8(state) ||
                    state > static_cast<uint8_t>(ObjectRecordState::Removed) ||
                    !ReadI64(object.localIdentifierInFile))
                {
                    return false;
                }
                object.state = static_cast<ObjectRecordState>(state);
                return ReadVector(object.properties, [](Reader& input, PropertyRecord& property)
                {
                    return input.ReadPropertyRecord(property);
                });
            }

            bool ReadPatchOperation(PatchOperation& operation)
            {
                uint8_t type = 0u;
                uint64_t index = 0u;
                if (!ReadU8(type) ||
                    type > static_cast<uint8_t>(PatchOperationType::RemoveObject) ||
                    !ReadObjectId(operation.target) ||
                    !ReadString(operation.property) ||
                    !ReadPropertyValue(operation.value) ||
                    !ReadObjectId(operation.object) ||
                    !ReadU64(index) ||
                    index > std::numeric_limits<size_t>::max() ||
                    !ReadBool(operation.hasIndex))
                {
                    return false;
                }
                operation.type = static_cast<PatchOperationType>(type);
                operation.index = static_cast<size_t>(index);
                return true;
            }

            bool ReadPrefabInstance(PrefabInstanceRecord& instance, const uint32_t cacheVersion)
            {
                if (!ReadObjectId(instance.instanceRoot) ||
                    !ReadObjectIdentifier(instance.sourcePrefab) ||
                    !ReadBool(instance.generatedReadOnly) ||
                    !ReadVector(instance.modifications, [](Reader& input, PatchOperation& operation)
                    {
                        return input.ReadPatchOperation(operation);
                    }) ||
                    !ReadVector(instance.addedObjects, [](Reader& input, ObjectRecord& object)
                    {
                        return input.ReadObjectRecord(object);
                    }) ||
                    !ReadVector(instance.correspondence, [](Reader& input, PrefabInstanceObjectCorrespondence& mapping)
                    {
                        return input.ReadObjectId(mapping.sourceObject) &&
                            input.ReadObjectId(mapping.instanceObject);
                    }))
                {
                    return false;
                }

                if (cacheVersion >= 2u &&
                    !ReadVector(instance.addedCorrespondence, [](Reader& input, PrefabInstanceObjectCorrespondence& mapping)
                    {
                        return input.ReadObjectId(mapping.sourceObject) &&
                            input.ReadObjectId(mapping.instanceObject);
                    }))
                {
                    return false;
                }

                return true;
            }

        private:
            static bool IsValidSerializedObjectReference(const ObjectIdentifier& reference)
            {
                return reference.IsValid() || (!reference.guid.IsValid() && !reference.localIdentifierInFile && reference.fileType == FileType::NonAssetType && reference.filePath.empty());
            }
            static constexpr uint32_t kMaxUncheckedCollectionElementCount = 4096u;
        };
    };
}
