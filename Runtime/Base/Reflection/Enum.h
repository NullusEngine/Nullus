/* ----------------------------------------------------------------------------
** Copyright (c) 2016 Austin Brunkhorst, All Rights Reserved.
**
** Enum.h
** --------------------------------------------------------------------------*/
#pragma once

#include "BaseDef.h"
#include "EnumBase.h"
#include <memory>

namespace NLS::meta
{
    class NLS_BASE_API Enum
    {
    public:
        bool IsValid(void) const;

        operator bool(void) const;

        bool operator ==(const Enum &rhs) const;
        bool operator !=(const Enum &rhs) const;

        std::string GetName(void) const;

        Type GetType(void) const;
        Type GetParentType(void) const;
        Type GetUnderlyingType(void) const;

        std::vector<std::string> GetKeys(void) const;
        std::vector<Variant> GetValues(void) const;

        std::string GetKey(const Argument &value) const;

        /** @brief Formats an enum value using the reflected key spelling.
         *         Returns an empty string when the value is not a member. */
        std::string GetKey(const Variant &value) const;
        bool TryGetKey(const Variant &value, std::string &key) const;
        Variant GetValue(const std::string &key) const;
        Variant FromBits(uint64_t bits) const;
        uint64_t GetBits(const Argument& value) const;

    private:
        friend struct TypeData;

        Enum(const EnumBase *base);

        std::shared_ptr<const EnumBase> m_base;
    };
}
