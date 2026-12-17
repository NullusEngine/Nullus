/* ----------------------------------------------------------------------------
** Copyright (c) 2016 Austin Brunkhorst, All Rights Reserved.
**
** ObjectWrapper.h
** --------------------------------------------------------------------------*/

#pragma once

#include <type_traits>

#include "BaseDef.h"
#include "VariantBase.h"

#include "Object/Object.h"
#include "Reflection/TypeID.h"

namespace NLS::meta
{
    class Type;

    class NLS_BASE_API ObjectWrapper : public VariantBase
    {
    public:
        ObjectWrapper(NLS::Object* instance, Type type);

        Type GetType(void) const override;
        void *GetPtr(void) const override;
        NLS::Object *GetObjectPointer(void) const override { return m_object; }
        template <typename T>
        T& GetObjectPointerAs(void) const
        {
            static_assert(std::is_pointer_v<T>, "ObjectWrapper pointer access requires a pointer type.");
            // Variant::GetValue<T>() returns T&, so the casted pointer needs
            // storage with a stable address. The conversion is recomputed on
            // every call on purpose: caching it against the wrapper address is
            // unsound because the allocator recycles a freed wrapper's address
            // for the next wrapper, which would resurface the previous
            // wrapper's cast - a stale, possibly dangling pointer. A small ring
            // keeps back-to-back reads (for example both operands of one
            // comparison) from overwriting each other's reference. It is
            // thread-local so concurrent readers do not race, and the per-T
            // template instance keeps const/non-const pointer spellings apart.
            struct SlotRing
            {
                T slots[8] {};
                unsigned next = 0;
            };
            static thread_local SlotRing ring;

            T& result = ring.slots[ring.next];
            ring.next = (ring.next + 1) & 7u;
            // Cast at T so multiple inheritance adjusts the address. A
            // mismatched target legitimately yields null, which callers
            // compare against nullptr.
            result = dynamic_cast<std::remove_cv_t<std::remove_pointer_t<T>>*>(m_object);
            return result;
        }

        int ToInt(void) const override;
        bool ToBool(void) const override;
        float ToFloat(void) const override;
        double ToDouble(void) const override;
        std::string ToString(void) const override;

        VariantBase *Clone(void) const override;

    private:
        NLS::Object* m_object;
        TypeID m_typeID;
        bool m_typeIsArray;
    };
}
