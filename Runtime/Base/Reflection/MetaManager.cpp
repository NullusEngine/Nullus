/* ----------------------------------------------------------------------------
** Copyright (c) 2016 Austin Brunkhorst, All Rights Reserved.
**
** MetaManager.cpp
** --------------------------------------------------------------------------*/

#include "Precompiled.h"

#include "MetaManager.h"

#include "Type.h"
#include "Variant.h"
#include "RuntimeMetaProperties.h"

#include "Debug/Assertion.h"

#include <algorithm>

namespace NLS::meta
{
    MetaManager::MetaManager(void) { }

        MetaManager::MetaManager(const MetaManager &rhs)
        {
            copy( rhs );
        }

        MetaManager::MetaManager(const MetaManager &&rhs)
            : m_properties( std::move( rhs.m_properties ) )
        {

        }

        const MetaManager &MetaManager::operator=(const MetaManager &rhs)
        {
            if (this == &rhs)
                return *this;

            for (auto &prop : m_properties)
                delete prop.second;
            m_properties.clear( );

            copy( rhs );

            return *this;
        }

        ///////////////////////////////////////////////////////////////////////

        MetaManager::MetaManager(const Initializer &properties)
        {
            for (auto &prop : properties)
            {
                NLS_ASSERT( prop.first.IsValid( ), 
                    "Invalid meta property registered."
                    "Make sure the property type is enabled in reflection."
                );

                SetProperty( prop.first, prop.second );
            }
        }

        MetaManager::~MetaManager(void)
        {
            for (auto &prop : m_properties)
                delete prop.second;
        }

        ///////////////////////////////////////////////////////////////////////

        Variant MetaManager::GetProperty(Type type) const
        {
            auto search = m_properties.find( type );

            if (search == m_properties.end( ))
                return { };

            return ObjectVariant( search->second );
        }

        bool MetaManager::HasTag(const std::string_view name) const
        {
            const auto* tags = GetProperty<Tag>();
            return tags && tags->HasTag(name);
        }

        ///////////////////////////////////////////////////////////////////////

        void MetaManager::SetProperty(Type type, const MetaProperty *prop)
        {
            auto search = m_properties.find( type );

            // delete old property if it exists
            if (search != m_properties.end( ))
                delete search->second;

            m_properties[ type ] = prop;
        }

        MetaManager::PropertyList MetaManager::GetProperties(void) const
        {
            PropertyList properties;

            for (auto &property : m_properties)
                properties.emplace_back( ObjectVariant( property.second ) );

            return properties;
        }

        Json MetaManager::SerializeJson(void) const
        {
            Json::object object { };

            for (auto &property : m_properties)
            {
                auto instance = ObjectVariant( property.second );

                auto type = instance.GetType( );

                object[ type.GetName( ) ] = type.SerializeJson( instance );
            }

            return object;
        }

    void MetaManager::copy(const MetaManager &rhs)
    {
        for (auto &prop : rhs.m_properties)
        {
            m_properties[ prop.first ] =
                prop.second->CloneMetaProperty();
        }
    }
}
