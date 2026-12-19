#include "Serialize/BinaryTransfer.h"

#include "Assets/Asset.h"
#include "Assets/AssetTypeRegistry.h"
#include "Assets/NpakArchive.h"
#include "Serialize/BinaryBuffer.h"
#include "Json/json.hpp"
#include "Reflection/Argument.h"
#include "Reflection/ArrayWrapper.h"
#include "Reflection/Enum.h"
#include "Reflection/Field.h"
#include "Reflection/RuntimeMetaProperties.h"
#include "Reflection/Type.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cstring>
#include <stdexcept>
#include <unordered_set>

namespace NLS::Core
{
namespace
{
using Bytes = std::span<const uint8_t>;
constexpr std::array<uint8_t, 4> kMagic{'N', 'L', 'B', 'T'};
constexpr uint32_t kVersion = 1u;
constexpr uint32_t kPlayerVersion = 2u;
constexpr size_t kNodeHeader = sizeof(uint8_t) + sizeof(uint32_t);

enum class Kind : uint8_t
{
    Object,
    Sequence,
    Boolean,
    Signed,
    Unsigned,
    Float,
    String,
    Enum,
    StringCodec,
    Null
};

void Require(bool valid, std::string_view reason = "Invalid or truncated binary transfer.")
{
    if (!valid)
        throw std::invalid_argument(std::string(reason));
}

uint32_t Length(size_t size)
{
    Require(size <= UINT32_MAX, "Binary transfer exceeds 32-bit length limits.");
    return static_cast<uint32_t>(size);
}

struct Node
{
    Kind kind = Kind::Null;
    Bytes data;
};

Node ReadNode(BinaryBufferReader& input, bool allowNull = false)
{
    uint8_t tag = 0;
    uint32_t size = 0;
    Node result;
    Require(input.ReadU8(tag) && input.ReadU32(size) && input.ReadSpan(size, result.data));
    Require(tag < static_cast<uint8_t>(Kind::Null) || (allowNull && tag == static_cast<uint8_t>(Kind::Null) && size == 0u));
    result.kind = static_cast<Kind>(tag);
    return result;
}

struct Field
{
    SerializedField layout;
    Node node;
};

struct Envelope
{
    std::string type;
    std::string identity;
    bool packaged = false;
    std::string schema;
    uint32_t version = 0;
    Node root;
};

Envelope ReadEnvelope(Bytes bytes)
{
    Require(IsBinaryTransfer(bytes));
    BinaryBufferReader input(bytes.subspan(kMagic.size()));
    uint32_t version = 0;
    Envelope result;
    Require(input.ReadU32(version) && (version == kVersion || version == kPlayerVersion) && input.ReadString(result.type) && input.ReadString(result.identity) && input.ReadString(result.schema) && input.ReadU32(result.version));
    result.packaged = version == kPlayerVersion;
    result.root = ReadNode(input);
    Require(input.IsComplete(), "Unexpected trailing bytes after a binary transfer.");
    return result;
}

struct Frame
{
    Kind kind = Kind::Object;
    std::vector<Field> fields;
    BinaryBufferWriter data;
    Node input;
    BinaryBufferReader elements;
    size_t count = 0;
    size_t next = 0;
    bool sequenceField = false;

    void Decode(Node source)
    {
        kind = source.kind;
        input = source;
        if (kind != Kind::Object && kind != Kind::Sequence)
            return;

        BinaryBufferReader reader(source.data);
        uint32_t length = 0;
        Require(reader.ReadU32(length));
        if (kind == Kind::Sequence)
        {
            Require(length <= reader.Remaining() / kNodeHeader);
            count = length;
            elements = reader;
            return;
        }

        Require(length <= reader.Remaining() / 8u);
        Bytes presence;
        Require(reader.ReadSpan((static_cast<size_t>(length) + 7u) / 8u, presence));
        if (length % 8u)
            Require((presence.back() >> (length % 8u)) == 0u);
        std::unordered_set<std::string> names;
        for (uint32_t i = 0; i < length; ++i)
        {
            auto& field = fields.emplace_back();
            Require(reader.ReadString(field.layout.name) && reader.ReadString(field.layout.typeName) && !field.layout.typeName.empty() && names.insert(field.layout.name).second,
                    "Invalid or duplicate binary field.");
        }
        for (size_t i = 0; i < fields.size(); ++i)
        {
            if (presence[i / 8u] & (1u << (i % 8u)))
                fields[i].node = ReadNode(reader);
        }
        Require(reader.IsComplete());
    }

    void Encode(BinaryBufferWriter& output) const
    {
        BinaryBufferWriter layout;
        if (kind == Kind::Object)
        {
            layout.WriteU32(Length(fields.size()));
            const auto start = layout.bytes.size();
            layout.bytes.resize(start + (fields.size() + 7u) / 8u, 0);
            for (size_t i = 0; i < fields.size(); ++i)
            {
                const auto& field = fields[i];
                if (field.node.kind != Kind::Null)
                    layout.bytes[start + i / 8u] |= static_cast<uint8_t>(1u << (i % 8u));
                layout.WriteString(field.layout.name);
                layout.WriteString(field.layout.typeName);
            }
        }
        else if (kind == Kind::Sequence)
        {
            Require(next == count);
            layout.WriteU32(Length(count));
        }
        output.WriteU8(static_cast<uint8_t>(kind));
        output.WriteU32(Length(layout.bytes.size() + data.bytes.size()));
        output.WriteBytes(layout.bytes.data(), layout.bytes.size());
        output.WriteBytes(data.bytes.data(), data.bytes.size());
    }
};

void TransferPlayerNode(
    const Node& node, BinaryBufferWriter& output, const std::function<AssetReference(const AssetReference&)>& remap,
    size_t depth, meta::Type type, const meta::AssetReference* referenceLayout)
{
    Require(depth < 128u, "Player transfer exceeds the maximum nesting depth.");
    Frame frame;
    frame.Decode(node);
    const auto text = [](const Node& value)
    {
        return std::string(reinterpret_cast<const char*>(value.data.data()), value.data.size());
    };
    const auto mapped = [&](const AssetReference& source)
    {
        auto target = remap(source);
        Require(target.guid.empty() && IsValidNpakPath(target.path), "Asset reference was not mapped to a packaged path.");
        return target;
    };
    if (frame.kind == Kind::Sequence)
    {
        for (; frame.next < frame.count; ++frame.next)
            TransferPlayerNode(ReadNode(frame.elements, true), frame.data, remap, depth + 1u, type.GetArrayType(), referenceLayout);
        Require(frame.elements.IsComplete());
    }
    else if (frame.kind == Kind::Object)
    {
        const auto find = [&](std::string_view name) -> Field*
        {
            const auto found = std::find_if(frame.fields.begin(), frame.fields.end(), [&](const auto& field)
                                            { return field.layout.name == name; });
            return found == frame.fields.end() ? nullptr : &*found;
        };
        static const meta::AssetReference standard;
        const auto& layout = referenceLayout ? *referenceLayout : standard;
        auto* guid = find(layout.guidField);
        auto* path = find(layout.pathField);
        auto* key = find(layout.subAssetField);
        const bool typed = referenceLayout || type.GetKey() == AssetReference::StaticMetaTypeKey();
        const bool legacy = !type.IsValid() && key && guid && path;
        AssetReference replacement;
        BinaryBufferWriter localId;
        if (typed || legacy)
        {
            Require(guid && path && guid->node.kind == Kind::String && path->node.kind == Kind::String,
                    "Asset reference is missing a GUID or path field.");
            AssetReference reference{text(guid->node), {}, text(path->node)};
            if (key && key->node.kind == Kind::String)
                reference.subAssetKey = text(key->node);
            else if (key)
            {
                BinaryBufferReader input(key->node.data.data(), key->node.data.size());
                Require(key->node.kind == Kind::Signed && input.ReadI64(reference.localId) && input.IsComplete(),
                        "Asset reference selector has an incompatible type.");
            }
            if (!reference.Empty())
            {
                replacement = mapped(reference);
                const auto replace = [](Field& field, const std::string& value)
                {
                    field.node.data = {reinterpret_cast<const uint8_t*>(value.data()), value.size()};
                };
                replace(*guid, replacement.guid);
                replace(*path, replacement.path);
                if (key && key->node.kind == Kind::String)
                    replace(*key, replacement.subAssetKey);
                else if (key)
                {
                    Require(replacement.localId > 0, "Packaged reference has no local identifier.");
                    localId.WriteI64(replacement.localId);
                    key->node.data = localId.bytes;
                }
            }
        }
        for (const auto& field : frame.fields)
        {
            if (field.node.kind == Kind::Null)
                continue;
            const auto& reflected = type.GetField(field.layout.name);
            auto childType = reflected.GetType();
            if (!childType.IsValid())
            {
                auto name = field.layout.typeName;
                if (name.ends_with("[]"))
                    name.resize(name.size() - 2u);
                childType = meta::Type::GetFromName(name);
            }
            TransferPlayerNode(field.node, frame.data, remap, depth + 1u, childType, reflected.GetMeta().GetProperty<meta::AssetReference>());
        }
    }
    else if (referenceLayout && frame.kind == Kind::String && !node.data.empty())
    {
        const auto source = AssetReference::Parse(text(node));
        const auto target = mapped(source);
        const auto encoded = source.subAssetKey.empty() ? target.path : target.Key();
        frame.data.WriteBytes(encoded.data(), encoded.size());
    }
    else
        frame.data.WriteBytes(node.data.data(), node.data.size());
    frame.Encode(output);
}

Kind ValueKind(const meta::Type& type)
{
    if (type.IsArray())
        return Kind::Sequence;
    if (type.HasStringJsonCodec())
        return Kind::StringCodec;
    switch (type.GetKind())
    {
        case meta::TypeKind::Bool:
            return Kind::Boolean;
        case meta::TypeKind::SignedInteger:
            return Kind::Signed;
        case meta::TypeKind::UnsignedInteger:
            return Kind::Unsigned;
        case meta::TypeKind::Float:
            return Kind::Float;
        case meta::TypeKind::String:
            return Kind::String;
        case meta::TypeKind::Enum:
            return Kind::Enum;
        default:
            return Kind::Object;
    }
}

std::string LayoutName(const meta::Type& type)
{
    return type.IsArray() ? type.GetArrayType().GetName() + "[]" : type.GetName();
}

void TransferNumber(Frame& frame, const meta::Variant& value, bool reading)
{
    const auto size = value.GetType().GetSize();
    Require(size == 1u || size == 2u || size == 4u || size == 8u, "Unsupported scalar width.");
    auto* raw = static_cast<uint8_t*>(value.GetRawPointer());
    Require(raw != nullptr);
    if (reading)
    {
        const auto bytes = frame.input.data;
        Require(bytes.size() == size && (frame.kind != Kind::Boolean || bytes[0] < 2u), "Binary scalar layout mismatch.");
        if constexpr (std::endian::native == std::endian::big)
            std::reverse_copy(bytes.begin(), bytes.end(), raw);
        else
            std::memcpy(raw, bytes.data(), size);
        return;
    }
    frame.data.WriteBytes(raw, size);
    if constexpr (std::endian::native == std::endian::big)
        std::reverse(frame.data.bytes.begin(), frame.data.bytes.end());
}

void EncodeDocumentNode(Frame& frame, const nlohmann::json& value, size_t depth)
{
    Require(depth > 0u, "Document exceeds the binary archive depth limit.");
    using Value = nlohmann::json::value_t;
    switch (value.type())
    {
        case Value::object:
            frame.kind = Kind::Object;
            for (auto it = value.begin(); it != value.end(); ++it)
            {
                Frame child;
                EncodeDocumentNode(child, *it, depth - 1u);
                frame.fields.push_back({{it.key(), it->type_name()}, {child.kind, {}}});
                if (child.kind != Kind::Null)
                    child.Encode(frame.data);
            }
            break;
        case Value::array:
            frame.kind = Kind::Sequence;
            frame.count = Length(value.size());
            for (const auto& item : value)
            {
                Frame child;
                EncodeDocumentNode(child, item, depth - 1u);
                child.Encode(frame.data);
                ++frame.next;
            }
            break;
        case Value::string:
        {
            const auto& string = value.get_ref<const std::string&>();
            frame.kind = Kind::String;
            frame.data.WriteBytes(string.data(), string.size());
            break;
        }
        case Value::boolean:
            frame.kind = Kind::Boolean;
            frame.data.WriteBool(value.get<bool>());
            break;
        case Value::number_integer:
            frame.kind = Kind::Signed;
            frame.data.WriteI64(value.get<int64_t>());
            break;
        case Value::number_unsigned:
            frame.kind = Kind::Unsigned;
            frame.data.WriteU64(value.get<uint64_t>());
            break;
        case Value::number_float:
            frame.kind = Kind::Float;
            frame.data.WriteDouble(value.get<double>());
            break;
        case Value::null:
            frame.kind = Kind::Null;
            break;
        default:
            throw std::invalid_argument("Unsupported document field.");
    }
}

nlohmann::json DecodeDocumentNode(const Node& node, size_t depth)
{
    Require(depth > 0u, "Document exceeds the binary archive depth limit.");
    BinaryBufferReader input(node.data);
    switch (node.kind)
    {
        case Kind::Object:
        {
            Frame frame;
            frame.Decode(node);
            auto result = nlohmann::json::object();
            for (const auto& field : frame.fields)
                result[field.layout.name] = DecodeDocumentNode(field.node, depth - 1u);
            return result;
        }
        case Kind::Sequence:
        {
            Frame frame;
            frame.Decode(node);
            auto result = nlohmann::json::array();
            for (size_t i = 0; i < frame.count; ++i)
                result.push_back(DecodeDocumentNode(ReadNode(frame.elements, true), depth - 1u));
            Require(frame.elements.IsComplete());
            return result;
        }
        case Kind::String:
            return std::string(node.data.begin(), node.data.end());
        case Kind::Boolean:
        {
            bool value;
            Require(input.ReadBool(value) && input.IsComplete());
            return value;
        }
        case Kind::Signed:
        {
            int64_t value;
            Require(input.ReadI64(value) && input.IsComplete());
            return value;
        }
        case Kind::Unsigned:
        {
            uint64_t value;
            Require(input.ReadU64(value) && input.IsComplete());
            return value;
        }
        case Kind::Float:
        {
            double value;
            Require(input.ReadDouble(value) && input.IsComplete());
            return value;
        }
        case Kind::Null:
            Require(node.data.empty());
            return nullptr;
        default:
            throw std::invalid_argument("Unexpected binary document field.");
    }
}

class BinaryTransfer final : public TransferBase
{
public:
    explicit BinaryTransfer(TransferPurpose purpose)
        : m_mode(ArchiveMode::Write), m_purpose(purpose)
    {
        m_stack.emplace_back();
    }

    BinaryTransfer(Node root, size_t maxDepth, std::vector<AssetDefinitionDiagnostic>& diagnostics)
        : m_mode(ArchiveMode::Read), m_maxDepth(maxDepth), m_diagnostics(&diagnostics)
    {
        m_stack.emplace_back().Decode(root);
    }

    ArchiveMode GetMode() const noexcept override { return m_mode; }
    TransferPurpose GetPurpose() const noexcept override { return m_purpose; }

    bool SkipUnknownField(std::string_view name) const override
    {
        Warn("binary-field-removed", "Ignoring a field absent from the current layout.", name);
        return true;
    }

    bool HasField(std::string_view name) const override
    {
        return FindField(name) != nullptr;
    }

    bool IsNullField(std::string_view name) const override
    {
        const auto* field = FindField(name);
        return field && field->node.kind == Kind::Null;
    }

    std::vector<std::string> GetFieldNames() const override
    {
        Require(m_stack.back().kind == Kind::Object, "Expected an object in the binary archive.");
        std::vector<std::string> names;
        for (const auto& field : m_stack.back().fields)
            names.push_back(field.layout.name);
        return names;
    }

    void TransferDocument(nlohmann::json& document) override
    {
        auto& frame = m_stack.back();
        Require(frame.kind == Kind::Object && m_stack.size() <= m_maxDepth);
        const auto depth = m_maxDepth - m_stack.size() + 1u;
        if (Reading())
            document = DecodeDocumentNode(frame.input, depth);
        else
        {
            Require(document.is_object() && frame.fields.empty() && frame.data.bytes.empty());
            EncodeDocumentNode(frame, document, depth);
        }
    }

    void ReadRoot(meta::Variant& value) override { ReadCurrent(value); }
    void WriteRoot(const meta::Variant& value) override { WriteCurrent(value); }

    void ReadField(std::string_view name, meta::Variant& value) override
    {
        const auto* field = FindField(name);
        if (!field)
        {
            Warn("binary-field-missing", "Keeping the default value for an absent field.", name);
            return;
        }
        if (field->node.kind == Kind::Null)
            return;
        Require(field->layout.typeName == LayoutName(value.GetType()), "Reflected field type differs from the binary layout.");
        PushRead(field->node);
        ReadCurrent(value);
        Pop();
    }

    void WriteField(std::string_view name, const meta::Variant& value) override
    {
        PushField(name, LayoutName(value.GetType()), ValueKind(value.GetType()));
        WriteCurrent(value);
        Pop();
    }

    void WriteNullField(std::string_view name) override
    {
        AddField(name, "null", Kind::Null);
    }

    void ReadCurrent(meta::Variant& value) override
    {
        Require(!value.IsConst(), "Cannot read into a const variant.");
        TransferValue(value);
    }

    void WriteCurrent(const meta::Variant& value) override
    {
        try
        {
            TransferValue(const_cast<meta::Variant&>(value));
        }
        catch (const std::invalid_argument& error)
        {
            throw std::invalid_argument(value.GetType().GetName() + ": " + error.what());
        }
    }

    bool BeginObjectField(std::string_view name) override
    {
        return BeginField(name, Kind::Object, "object");
    }

    void EndObject() override { Pop(); }

    bool BeginSequenceField(std::string_view name, size_t& count) override
    {
        if (!BeginField(name, Kind::Sequence, "sequence"))
            return false;
        BeginSequence(count);
        m_stack.back().sequenceField = true;
        return true;
    }

    void BeginSequence(size_t& count) override
    {
        auto& current = m_stack.back();
        if (Reading())
        {
            Require(current.kind == Kind::Sequence);
            count = current.count;
        }
        else
        {
            Require(current.data.bytes.empty() && current.fields.empty());
            current.kind = Kind::Sequence;
            current.count = Length(count);
        }
    }

    void BeginSequenceElement(size_t index) override
    {
        auto& parent = m_stack.back();
        Require(parent.kind == Kind::Sequence && parent.next == index && index < parent.count);
        ++parent.next;
        if (Reading())
            PushRead(ReadNode(parent.elements));
        else
            Push();
    }

    void EndSequenceElement() override { Pop(); }

    void EndSequence() override
    {
        const auto& current = m_stack.back();
        Require(current.kind == Kind::Sequence && current.next == current.count);
        if (Reading())
            Require(current.elements.IsComplete());
        if (current.sequenceField)
            Pop();
    }

    void Finish(BinaryBufferWriter& output) const
    {
        Require(m_stack.size() == 1u, "Incomplete binary archive scopes.");
        m_stack.front().Encode(output);
    }

    void FinishRead() const
    {
        Require(m_stack.size() == 1u, "Incomplete binary archive scopes.");
    }

private:
    bool Reading() const { return m_mode == ArchiveMode::Read; }

    void Warn(const char* code, const char* reason, std::string_view name) const
    {
        if (m_diagnostics)
            m_diagnostics->push_back({AssetDefinitionDiagnosticSeverity::Warning, code, reason, {}, std::string(name)});
    }

    const Field* FindField(std::string_view name) const
    {
        const auto& frame = m_stack.back();
        Require(frame.kind == Kind::Object);
        const auto found = std::find_if(frame.fields.begin(), frame.fields.end(), [&](const Field& field)
                                        { return field.layout.name == name; });
        return found == frame.fields.end() ? nullptr : &*found;
    }

    void AddField(std::string_view name, const std::string& type, Kind kind)
    {
        if (FindField(name))
            throw std::invalid_argument("Repeated binary field '" + std::string(name) + "' of type " + type + ".");
        m_stack.back().fields.push_back({{std::string(name), type}, {kind, {}}});
    }

    void Push()
    {
        Require(m_stack.size() <= m_maxDepth, "Binary transfer exceeds the configured depth limit.");
        m_stack.emplace_back();
    }

    void PushRead(Node input)
    {
        Push();
        m_stack.back().Decode(input);
    }

    void PushField(std::string_view name, const std::string& type, Kind kind)
    {
        AddField(name, type, kind);
        Push();
    }

    bool BeginField(std::string_view name, Kind kind, const std::string& type)
    {
        if (!Reading())
        {
            PushField(name, type, kind);
            return true;
        }
        const auto* field = FindField(name);
        if (!field)
        {
            Warn("binary-field-missing", "Keeping the default value for an absent field.", name);
            return false;
        }
        Require(field->node.kind == kind, "Unexpected container in binary transfer.");
        PushRead(field->node);
        return true;
    }

    void Pop()
    {
        Require(m_stack.size() > 1u);
        if (!Reading())
            m_stack.back().Encode(m_stack[m_stack.size() - 2u].data);
        m_stack.pop_back();
    }

    void TransferArray(meta::Variant& value)
    {
        auto array = value.GetArray();
        Require(array.IsValid(), "Invalid reflected array.");
        size_t count = array.Size();
        BeginSequence(count);
        if (Reading())
        {
            Require(!array.IsConst() && array.CanSetValue() && (count == array.Size() || array.CanResize()),
                    "Binary destination array is not writable.");
            if (count != array.Size())
                array.Resize(count);
        }
        for (size_t i = 0; i < count; ++i)
        {
            BeginSequenceElement(i);
            auto element = array.GetValue(i);
            TransferValue(element);
            if (Reading())
                array.SetValue(i, element);
            EndSequenceElement();
        }
        EndSequence();
    }

    void TransferValue(meta::Variant& value)
    {
        Require(value.IsValid() && (!Reading() || !value.IsConst()), "Invalid reflected value for binary transfer.");
        const auto type = value.GetType();
        if (const auto* asset = static_cast<const Asset*>(type.CastToReflectedBase(value, Asset::StaticMetaTypeKey())))
        {
            ObjectArchive archive(*this);
            const_cast<Asset*>(asset)->Transfer(archive);
            return;
        }
        Require(!type.IsPointer(), "Cannot store an untyped pointer in a binary transfer.");
        const auto kind = ValueKind(type);
        auto& frame = m_stack.back();
        if (Reading())
            Require(frame.kind == kind, "Binary value does not match the field type.");
        else
            frame.kind = kind;
        switch (kind)
        {
            case Kind::Boolean:
            case Kind::Signed:
            case Kind::Unsigned:
            case Kind::Float:
                TransferNumber(frame, value, Reading());
                break;
            case Kind::String:
            case Kind::StringCodec:
            {
                if (Reading())
                {
                    const auto bytes = frame.input.data;
                    std::string text(reinterpret_cast<const char*>(bytes.data()), bytes.size());
                    if (kind == Kind::String)
                        value.GetValue<std::string>() = std::move(text);
                    else
                        type.DeserializeJson(value, NLS::Json(std::move(text)));
                }
                else if (kind == Kind::String)
                {
                    const auto& text = value.GetValue<std::string>();
                    frame.data.WriteBytes(text.data(), text.size());
                }
                else
                {
                    const auto text = type.SerializeJson(value, false).string_value();
                    frame.data.WriteBytes(text.data(), text.size());
                }
                break;
            }
            case Kind::Enum:
            {
                const auto& enumeration = type.GetEnum();
                const auto width = enumeration.GetUnderlyingType().GetSize();
                Require(width == 1u || width == 2u || width == 4u || width == 8u, "Invalid enum width.");
                if (Reading())
                {
                    Require(frame.input.data.size() == width, "Binary enum width mismatch.");
                    uint64_t bits = 0;
                    for (size_t i = 0; i < width; ++i)
                        bits |= static_cast<uint64_t>(frame.input.data[i]) << (i * 8u);
                    Require(value.AssignFrom(enumeration.FromBits(bits)), "Cannot restore enum bits.");
                }
                else
                {
                    const auto bits = enumeration.GetBits(value);
                    for (size_t i = 0; i < width; ++i)
                        frame.data.WriteU8(static_cast<uint8_t>(bits >> (i * 8u)));
                }
                break;
            }
            case Kind::Object:
            {
                ObjectArchive archive(*this);
                archive.TransferObject(value);
                break;
            }
            case Kind::Sequence:
                TransferArray(value);
                break;
            case Kind::Null:
                throw std::invalid_argument("A scalar value cannot be null.");
        }
    }

    ArchiveMode m_mode;
    TransferPurpose m_purpose = TransferPurpose::Document;
    size_t m_maxDepth = 128u;
    std::vector<AssetDefinitionDiagnostic>* m_diagnostics = nullptr;
    std::vector<Frame> m_stack;
};
} // namespace

bool IsBinaryTransfer(Bytes bytes)
{
    return bytes.size() >= kMagic.size() && std::equal(kMagic.begin(), kMagic.end(), bytes.begin());
}

std::optional<std::vector<SerializedField>> BinaryTransferLayout(Bytes bytes)
{
    try
    {
        Frame root;
        root.Decode(ReadEnvelope(bytes).root);
        std::vector<SerializedField> fields;
        fields.reserve(root.fields.size());
        for (auto& member : root.fields)
            fields.push_back(std::move(member.layout));
        return fields;
    }
    catch (const std::invalid_argument&)
    {
        return std::nullopt;
    }
}

std::vector<uint8_t> TransferBinaryForPlayer(
    Bytes bytes, AssetId source, std::string_view fileName,
    const std::function<AssetReference(const AssetReference&)>& remap)
{
    const auto envelope = ReadEnvelope(bytes);
    Require(!envelope.packaged && IsValidNpakPath(std::string(fileName)) && remap, "Invalid player transfer request.");
    if (!envelope.type.empty())
        Require(source.IsValid() && envelope.identity == source.ToString(), "Binary definition owner does not match its artifact.");
    else
        Require(envelope.identity.empty() && envelope.schema.empty() && !envelope.version);
    BinaryBufferWriter output;
    output.WriteBytes(kMagic.data(), kMagic.size());
    output.WriteU32(kPlayerVersion);
    output.WriteString(envelope.type);
    output.WriteString(envelope.type.empty() ? std::string{} : std::string(fileName));
    output.WriteString(envelope.schema);
    output.WriteU32(envelope.version);
    const auto* descriptor = AssetTypeRegistry::Get().FindById(envelope.type);
    const auto rootType = descriptor && descriptor->definition ?
                              meta::ResolveTypeByKey(descriptor->definition->definitionTypeKey, false) :
                              meta::Type{};
    TransferPlayerNode(envelope.root, output, remap, 0u, rootType, nullptr);
    return std::move(output.bytes);
}

std::vector<uint8_t> WriteBinaryTransfer(const meta::Variant& value, const AssetDefinitionWriteOptions* definition, TransferPurpose purpose)
{
    BinaryTransfer backend(purpose);
    backend.WriteRoot(value);
    BinaryBufferWriter output;
    output.WriteBytes(kMagic.data(), kMagic.size());
    output.WriteU32(kVersion);
    output.WriteString(definition ? definition->assetTypeId.value : std::string{});
    output.WriteString(definition ? definition->assetId.ToString() : std::string{});
    output.WriteString(definition ? definition->schemaId : std::string{});
    output.WriteU32(definition ? definition->schemaVersion : 0u);
    backend.Finish(output);
    return std::move(output.bytes);
}

bool ReadBinaryTransfer(meta::Variant& value, Bytes bytes, const AssetDefinitionReadOptions* definition,
                        std::vector<AssetDefinitionDiagnostic>& diagnostics)
{
    const auto fail = [&](std::string code, std::string message)
    {
        diagnostics.push_back({AssetDefinitionDiagnosticSeverity::Error, std::move(code), std::move(message), {}, {}});
        return false;
    };
    try
    {
        const auto envelope = ReadEnvelope(bytes);
        if (definition)
        {
            if (envelope.type.empty() || (!definition->expectedAssetTypeId.Empty() && MakeAssetTypeId(envelope.type) != MakeAssetTypeId(definition->expectedAssetTypeId.value)))
                return fail("definition-type-mismatch", "Unexpected binary asset type.");
            if (envelope.packaged)
            {
                if (definition->expectedAssetId.IsValid() || !IsValidNpakPath(envelope.identity))
                    return fail("definition-asset-id-mismatch", "Invalid packaged definition identity.");
            }
            else
            {
                const auto guid = NLS::Guid::TryParse(envelope.identity);
                if (!guid || !guid->IsValid())
                    return fail("definition-asset-id-invalid", "Missing or invalid binary asset identity.");
                if (definition->expectedAssetId.IsValid() && definition->expectedAssetId != AssetId(*guid))
                    return fail("definition-asset-id-mismatch", "Unexpected binary asset identity.");
            }
            if (envelope.schema.empty() || (!definition->expectedSchemaId.empty() && envelope.schema != definition->expectedSchemaId))
                return fail("definition-schema-mismatch", "Unexpected binary asset schema.");
            if (!definition->AcceptsSchemaVersion(envelope.version))
                return fail("definition-schema-version-mismatch", "Unexpected binary schema version.");
        }
        else if (!envelope.type.empty() || !envelope.identity.empty() || !envelope.schema.empty() || envelope.version != 0u)
            return fail("definition-format-invalid", "Expected an unwrapped binary object transfer.");

        BinaryTransfer backend(envelope.root, definition ? definition->maxDepth : 128u, diagnostics);
        backend.ReadRoot(value);
        backend.FinishRead();
        return true;
    }
    catch (const std::exception& exception)
    {
        return fail("definition-binary-invalid", exception.what());
    }
}
} // namespace NLS::Core
