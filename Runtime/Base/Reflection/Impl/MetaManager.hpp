/* ----------------------------------------------------------------------------
** Copyright (c) 2016 Austin Brunkhorst, All Rights Reserved.
**
** MetaManager.hpp
** --------------------------------------------------------------------------*/

#pragma once

#include "../Type.h"
#include "Debug/Assertion.h"

namespace NLS::meta
{
    template<typename PropertyType>
    const PropertyType *MetaManager::GetProperty(void) const
    {
        static_assert( std::is_base_of<MetaProperty, PropertyType>::value,
            "Type must be a MetaProperty."
        );

        // Do not cache this in a function local static: the first call can
        // happen before the reflection database exists (static initialization
        // order), which would freeze InvalidTypeID forever. The lookup is a
        // single map find on a minted key, which is cheap enough per call.
        const auto type = NLS_TYPEOF( PropertyType );
        if ( !type.IsValid( ) )
            return nullptr;

        const auto search = m_properties.find( type );

        // doesn't exist
        if (search == m_properties.end( ))
            return nullptr;

        const auto *property = search->second;
        // The stored pointer is typed by the key, but a registration mistake
        // would otherwise surface as silent type confusion.
        NLS_ASSERT( dynamic_cast<const PropertyType *>( property ) != nullptr,
            "Meta property type mismatch"
        );
        return static_cast<const PropertyType*>( property );
    }
}
