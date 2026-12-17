/* ----------------------------------------------------------------------------
** Copyright (c) 2016 Austin Brunkhorst, All Rights Reserved.
**
** VariantContainer.hpp
** --------------------------------------------------------------------------*/

#pragma once

#include "../Type.h"
#include "../../Common/Compiler.h"

#if defined(COMPILER_MSVC)

#pragma warning(push)

// unused template parameters
#pragma warning(disable : 4544)

// implicit conversion performance warnings
#pragma warning(disable : 4800)

// possible loss of data
#pragma warning(disable : 4244)

#endif

#define DEFAULT_TYPE_HANDLER_IMPL(typeName)                                                      \
    template<typename T>                                                                         \
    template<typename U>                                                                         \
    typeName VariantContainer<T>::get##typeName(                                                 \
        typename std::enable_if<                                                                 \
            !std::is_convertible<typename meta_traits::TypeOrEnumType<U>::type, typeName>::value \
        >::type*                                                                                 \
        ) const                                                                                  \
    {                                                                                            \
        return typeName( );                                                                      \
    }                                                                                            \
    template<typename T>                                                                         \
    template<typename U>                                                                         \
    typeName VariantContainer<T>::get##typeName(                                                 \
        typename std::enable_if<                                                                 \
            std::is_convertible<typename meta_traits::TypeOrEnumType<U>::type, typeName>::value  \
        >::type*                                                                                 \
    ) const                                                                                      \
    {                                                                                            \
        return static_cast<typeName>( m_value );                                                 \
    }                                                                                            \

namespace NLS::meta
{
        template<typename T>
        VariantContainer<T>::VariantContainer(const NonRefType &value)
            : m_value( const_cast<NonRefType&>( value ) )
        {
        
        }

        ///////////////////////////////////////////////////////////////////////

        template<typename T>
        VariantContainer<T>::VariantContainer(const NonRefType &&value)
            : m_value( std::move( const_cast<NonRefType&&>( value ) ) )
        {
        
        }

        ///////////////////////////////////////////////////////////////////////

        template<typename T>
        Type VariantContainer<T>::GetType(void) const
        {
            return NLS_TYPEOF( T );
        }

        ///////////////////////////////////////////////////////////////////////

        template<typename T>
        int VariantContainer<T>::ToInt(void) const
        {
            return getint( );
        }

        ///////////////////////////////////////////////////////////////////////

        template<typename T>
        bool VariantContainer<T>::ToBool(void) const
        {
            return getbool( );
        }

        ///////////////////////////////////////////////////////////////////////

        template<typename T>
        float VariantContainer<T>::ToFloat(void) const
        {
            return getfloat( );
        }

        ///////////////////////////////////////////////////////////////////////

        template<typename T>
        double VariantContainer<T>::ToDouble(void) const
        {
            return getdouble( );
        }

        ///////////////////////////////////////////////////////////////////////

        template<typename T>
        std::string VariantContainer<T>::ToString(void) const
        {
            return getString( );
        }

        template<typename T>
        bool VariantContainer<T>::AssignFrom(const VariantBase& value)
        {
            if (GetType() != value.GetType())
                return false;

            using ValueType = std::remove_cv_t<NonRefType>;
            if constexpr (std::is_assignable_v<decltype((m_value)), const ValueType&>)
            {
                const auto* source = static_cast<const ValueType*>(value.GetPtr());
                if (source == nullptr)
                    return false;
                m_value = *source;
                return true;
            }
            return false;
        }

        ///////////////////////////////////////////////////////////////////////

        template<typename T>
        void *VariantContainer<T>::GetPtr(void) const
        {
            return const_cast<void*>(
                reinterpret_cast<const void*>( 
                    std::addressof( m_value )
                )
            );
        }

        template<typename T>
        NLS::Object *VariantContainer<T>::GetObjectPointer(void) const
        {
            using ValueType = std::remove_cv_t<std::remove_reference_t<T>>;
            if constexpr (std::is_pointer_v<ValueType> && std::is_convertible_v<ValueType, NLS::Object*>)
                return static_cast<NLS::Object*>(m_value);
            else if constexpr (std::is_convertible_v<ValueType*, NLS::Object*>)
                return static_cast<NLS::Object*>(const_cast<ValueType*>(std::addressof(m_value)));
            return nullptr;
        }

        ///////////////////////////////////////////////////////////////////////

        template<typename T>
        VariantBase *VariantContainer<T>::Clone(void) const
        {
            if constexpr (
                std::is_reference<T>::value &&
                (std::is_base_of<NLS::Object, typename std::remove_cv<NonRefType>::type>::value ||
                 !std::is_copy_constructible<NonRefType>::value))
            {
                return new VariantContainer<T>(m_value);
            }
            else
            {
                // use the non reference type to ensure a copy is made
                return new VariantContainer<NonRefType>( m_value );
            }
        }

        template<typename T>
        void VariantContainer<T>::OnSerialize(Json::object &output) const
        {
            onSerialize( output );
        }

        template<typename T>
        void VariantContainer<T>::OnDeserialize(const Json &input)
        { 
            onDeserialize( input );
        }

        ///////////////////////////////////////////////////////////////////////

        DEFAULT_TYPE_HANDLER_IMPL( int );
        DEFAULT_TYPE_HANDLER_IMPL( bool );
        DEFAULT_TYPE_HANDLER_IMPL( float );
        DEFAULT_TYPE_HANDLER_IMPL( double );

        template<typename T>
        template<typename U>
        std::string VariantContainer<T>::getString(
            typename std::enable_if<
                !std::is_arithmetic<U>::value
            >::type*
        ) const
        {
            if constexpr (std::is_same_v<std::remove_cv_t<std::remove_reference_t<U>>, std::string>)
                return m_value;
            return std::string( );
        }

        template<typename T>
        template<typename U>
        std::string VariantContainer<T>::getString(
            typename std::enable_if<
                std::is_arithmetic<U>::value
            >::type*
        ) const
        {
            return std::to_string( m_value );
        }

        template<typename T>
        template<typename U>
        void VariantContainer<T>::onSerialize(
            Json::object &output, 
            typename std::enable_if<
                !std::is_pointer<U>::value && std::is_base_of<NLS::Object, U>::value
            >::type*
        ) const
        {
            // engine-style Object is a runtime identity root. Reflection no longer
            // serializes Object values through virtual Object hooks.
        }
        
        template<typename T>
        template<typename U>
        void VariantContainer<T>::onSerialize(
            Json::object &output,
            typename std::enable_if<
            std::is_pointer<U>::value || !std::is_base_of<NLS::Object, U>::value
            >::type*
        ) const
        {
            // do nothing
        }

        template<typename T>
        template<typename U>
        void VariantContainer<T>::onDeserialize(
            const Json &input,
            typename std::enable_if<
                !std::is_pointer<U>::value && std::is_base_of<NLS::Object, U>::value
            >::type*
        ) 
        {
            // engine-style Object is a runtime identity root. Reflection no longer
            // deserializes Object values through virtual Object hooks.
        }
        
        template<typename T>
        template<typename U>
        void VariantContainer<T>::onDeserialize(
            const Json &input,
            typename std::enable_if<
                std::is_pointer<U>::value || !std::is_base_of<NLS::Object, U>::value
            >::type*
        )
        {
            // do nothing
        }
}

#undef DEFAULT_TYPE_HANDLER_IMPL

#if defined(COMPILER_MSVC)

#pragma warning(pop)

#endif
