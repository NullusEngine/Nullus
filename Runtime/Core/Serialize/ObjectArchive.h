#pragma once

#include "CoreDef.h"
#include "JsonFwd.h"
#include "Reflection/Variant.h"

#include <array>
#include <concepts>
#include <cstddef>
#include <initializer_list>
#include <limits>
#include <map>
#include <string>
#include <string_view>
#include <stdexcept>
#include <utility>
#include <vector>

namespace NLS::Core
{
/// @brief Selects the fields written by a transfer independently of its wire format.
enum class TransferPurpose
{
    Document,
    GameRelease
};

/// @brief Determines whether a reflected member belongs in a player build.
/// @param field Reflected field being visited.
/// @return False for editor-only and transient fields.
NLS_CORE_API bool IncludeInGameRelease(const meta::Field& field);

enum class ArchiveMode
{
    Read,
    Write
};

// Format-specific transfer backends implement these value operations.
// ObjectArchive owns reflected field traversal so text and binary backends see
// the same field set across both the transfer split and the traversal above.
class NLS_CORE_API TransferBase
{
public:
    virtual ~TransferBase() = default;

    virtual ArchiveMode GetMode() const noexcept = 0;

    /// @brief Describes the intended consumer of this transfer.
    /// @return The write purpose, defaulting to ordinary document transfer.
    virtual TransferPurpose GetPurpose() const noexcept { return TransferPurpose::Document; }
    /// @brief Reports a stored field absent from the declaration being read.
    /// @param name Unrecognized field name.
    /// @return True if this backend may skip the field during layout migration.
    virtual bool SkipUnknownField(std::string_view name) const { return false; }

    virtual bool HasField(std::string_view name) const = 0;
    virtual bool IsNullField(std::string_view name) const = 0;
    virtual std::vector<std::string> GetFieldNames() const = 0;
    /// @brief Transfers a versioned value tree at the current object scope.
    /// @param document Source fields on write or the restored fields on read.
    virtual void TransferDocument(nlohmann::json& document) = 0;

    virtual void ReadRoot(meta::Variant& value) = 0;
    virtual void WriteRoot(const meta::Variant& value) = 0;
    virtual void ReadField(std::string_view name, meta::Variant& value) = 0;
    virtual void WriteField(std::string_view name, const meta::Variant& value) = 0;
    virtual void WriteNullField(std::string_view name) = 0;
    virtual void ReadCurrent(meta::Variant& value) = 0;
    virtual void WriteCurrent(const meta::Variant& value) = 0;
    virtual bool BeginObjectField(std::string_view name) = 0;
    virtual void EndObject() = 0;
    virtual bool BeginSequenceField(std::string_view name, size_t& count) = 0;
    virtual void BeginSequence(size_t& count) = 0;
    virtual void BeginSequenceElement(size_t index) = 0;
    virtual void EndSequenceElement() = 0;
    virtual void EndSequence() = 0;
};

class NLS_CORE_API ObjectArchive
{
public:
    explicit ObjectArchive(TransferBase& backend) noexcept;

    ArchiveMode GetMode() const noexcept;
    bool IsReading() const noexcept;
    bool IsWriting() const noexcept;

    /// @brief Allows custom asset transfers to omit editor-only data when publishing.
    /// @return True only for player release writes.
    bool IsGameRelease() const noexcept;
    bool HasField(std::string_view name) const;
    bool IsNullField(std::string_view name) const;
    std::vector<std::string> GetFieldNames() const;
    void ValidateObjectFields(const meta::Variant& value) const;
    void ValidateObjectFields(const meta::Variant& value,
        std::initializer_list<std::string_view> additionalFields) const;

    /// @brief Transfers a dynamically shaped object using the active archive encoding.
    /// @param document An object with named fields, sequences and scalar values.
    /// @note Use at the start of an object scope whose complete layout belongs to the asset.
    void TransferDocument(nlohmann::json& document)
    {
        m_backend.TransferDocument(document);
    }

    void TransferRoot(meta::Variant& value);
    void TransferRoot(const meta::Variant& value);
    void TransferField(std::string_view name, meta::Variant& value);
    void TransferField(std::string_view name, const meta::Variant& value);
    void TransferNullField(std::string_view name);
    void TransferCurrent(meta::Variant& value);
    void TransferCurrent(const meta::Variant& value);
    bool BeginObjectField(std::string_view name);
    void EndObject();

    template<class T>
    void TransferField(std::string_view name, T& value)
    {
        meta::Variant reflected(value, meta::variant_policy::NoCopy {});
        TransferField(name, reflected);
    }

    template<class T>
    void TransferCurrent(T& value)
    {
        meta::Variant reflected(value, meta::variant_policy::NoCopy {});
        TransferCurrent(reflected);
    }

    template<class T, class TransferElement>
        requires std::invocable<TransferElement, ObjectArchive&, T&>
    void TransferSequence(std::string_view name, std::vector<T>& values, TransferElement&& transferElement,
                          size_t maxCount = (std::numeric_limits<size_t>::max)())
    {
        size_t count = values.size();
        if (!m_backend.BeginSequenceField(name, count))
            return;
        if (count > maxCount)
            throw std::invalid_argument("Serialized sequence exceeds its configured element limit.");
        if (IsReading())
            values.resize(count);
        for (size_t index = 0; index < count; ++index)
        {
            m_backend.BeginSequenceElement(index);
            std::forward<TransferElement>(transferElement)(*this, values[index]);
            m_backend.EndSequenceElement();
        }
        m_backend.EndSequence();
    }

    template<class T>
    void TransferSequence(std::string_view name, std::vector<T>& values)
    {
        TransferSequence(name, values, [](ObjectArchive& archive, T& item)
        {
            archive.TransferCurrent(item);
        });
    }

    template<class T>
    void TransferSequence(std::string_view name, std::vector<T>& values, size_t maxCount)
    {
        TransferSequence(name, values, [](ObjectArchive& archive, T& item)
        {
            archive.TransferCurrent(item);
        }, maxCount);
    }

    template<class T, size_t Count, class TransferElement>
    void TransferSequence(std::string_view name, std::array<T, Count>& values, TransferElement&& transferElement)
    {
        size_t count = Count;
        if (!m_backend.BeginSequenceField(name, count))
            return;
        if (count != Count)
            throw std::invalid_argument("Serialized fixed-size sequence has an unexpected length.");
        for (size_t index = 0; index < Count; ++index)
        {
            m_backend.BeginSequenceElement(index);
            std::forward<TransferElement>(transferElement)(*this, values[index]);
            m_backend.EndSequenceElement();
        }
        m_backend.EndSequence();
    }

    template<class T, size_t Count>
    void TransferSequence(std::string_view name, std::array<T, Count>& values)
    {
        TransferSequence(name, values, [](ObjectArchive& archive, T& item)
        {
            archive.TransferCurrent(item);
        });
    }

    template<class T, class TransferElement>
        requires std::invocable<TransferElement, ObjectArchive&, T&>
    void TransferSequence(std::vector<T>& values, TransferElement&& transferElement,
                          size_t maxCount = (std::numeric_limits<size_t>::max)())
    {
        size_t count = values.size();
        m_backend.BeginSequence(count);
        if (count > maxCount)
            throw std::invalid_argument("Serialized sequence exceeds its configured element limit.");
        if (IsReading())
            values.resize(count);
        for (size_t index = 0; index < count; ++index)
        {
            m_backend.BeginSequenceElement(index);
            std::forward<TransferElement>(transferElement)(*this, values[index]);
            m_backend.EndSequenceElement();
        }
        m_backend.EndSequence();
    }

    template<class T>
    void TransferSequence(std::vector<T>& values)
    {
        TransferSequence(values, [](ObjectArchive& archive, T& item)
        {
            archive.TransferCurrent(item);
        });
    }

    template<class T>
    void TransferSequence(std::vector<T>& values, size_t maxCount)
    {
        TransferSequence(values, [](ObjectArchive& archive, T& item)
        {
            archive.TransferCurrent(item);
        }, maxCount);
    }

    template<class T, size_t Count, class TransferElement>
        requires std::invocable<TransferElement, ObjectArchive&, T&>
    void TransferSequence(std::array<T, Count>& values, TransferElement&& transferElement)
    {
        size_t count = Count;
        m_backend.BeginSequence(count);
        if (count != Count)
            throw std::invalid_argument("Serialized fixed-size sequence has an unexpected length.");
        for (size_t index = 0; index < Count; ++index)
        {
            m_backend.BeginSequenceElement(index);
            std::forward<TransferElement>(transferElement)(*this, values[index]);
            m_backend.EndSequenceElement();
        }
        m_backend.EndSequence();
    }

    template<class T, size_t Count>
    void TransferSequence(std::array<T, Count>& values)
    {
        TransferSequence(values, [](ObjectArchive& archive, T& item)
        {
            archive.TransferCurrent(item);
        });
    }

    template<class T>
    bool TransferMap(std::string_view name, std::map<std::string, T>& values,
                     size_t maxCount = (std::numeric_limits<size_t>::max)())
    {
        if (!BeginObjectField(name))
            return false;

        if (IsWriting())
        {
            if (values.size() > maxCount)
                throw std::invalid_argument("Serialized map exceeds its configured element limit.");
            for (auto& [key, value] : values)
                TransferField(key, value);
        }
        else
        {
            const auto names = GetFieldNames();
            if (names.size() > maxCount)
                throw std::invalid_argument("Serialized map exceeds its configured element limit.");

            std::map<std::string, T> candidate;
            for (const auto& key : names)
            {
                T value {};
                TransferField(key, value);
                candidate.emplace(key, std::move(value));
            }
            values = std::move(candidate);
        }

        EndObject();
        return true;
    }

    // The same reflection metadata determines the serialized fields for every
    // archive backend. Special asset Transfer implementations can instead call
    // TransferField for a selected field set or TransferRoot for scalar assets.
    void TransferObject(meta::Variant& value);
    void TransferObject(meta::Variant& value, std::initializer_list<std::string_view> customFields);
    void TransferObject(const meta::Variant& value);
    void TransferObject(const meta::Variant& value, std::initializer_list<std::string_view> customFields);

private:
    TransferBase& m_backend;
};
}
