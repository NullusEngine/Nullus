/* ----------------------------------------------------------------------------
** Copyright (c) 2016 Austin Brunkhorst, All Rights Reserved.
**
** Variant.cpp
** --------------------------------------------------------------------------*/

#include "Precompiled.h"

#include "Variant.h"

#include "Type.h"

namespace NLS::meta
{
    namespace
    {
        class RawObjectContainer final : public VariantBase
        {
        public:
            RawObjectContainer(void* data, const Type& type)
                : m_data(data)
                , m_type(type)
            {
            }

            Type GetType(void) const override { return m_type; }
            void* GetPtr(void) const override { return m_data; }
            int ToInt(void) const override { return 0; }
            bool ToBool(void) const override { return m_data != nullptr; }
            float ToFloat(void) const override { return 0.0f; }
            double ToDouble(void) const override { return 0.0; }
            std::string ToString(void) const override { return m_type.GetName(); }
            VariantBase* Clone(void) const override { return new RawObjectContainer(m_data, m_type); }

        private:
            void* m_data;
            Type m_type;
        };
    }

    Variant::Variant(void)
        : m_isConst( true )
        , m_base( nullptr ) { }

    Variant::Variant(void* data, const Type& type, raw_object_t)
        : m_isConst(false)
        , m_base(data != nullptr ? new RawObjectContainer(data, type) : nullptr)
    {
    }

        Variant::Variant(const Variant &rhs)
            : m_isConst( rhs.m_isConst )
            , m_base( rhs.m_base ? rhs.m_base->Clone( ) : nullptr ) { }

        Variant::Variant(Variant &&rhs)
            : m_isConst( rhs.m_isConst )
            , m_base( rhs.m_base )
        {
            rhs.m_isConst = true;
            rhs.m_base = nullptr;
        }

        Variant::~Variant(void)
        {
            delete m_base;
        }

        Variant &Variant::operator=(const Variant &rhs)
        {
            // Swap now exchanges the const flag together with the payload, so
            // *this inherits rhs's const-ness from the temporary copy.
            if (this != &rhs)
            {
                Variant copy(rhs);
                copy.Swap(*this);
            }

            return *this;
        }

        Variant &Variant::operator=(Variant &&rhs)
        {
            if (this != &rhs)
            {
                // Move the payload and its const flag across, then release
                // whatever *this used to own through the temporary.
                rhs.Swap(*this);
                Variant().Swap(rhs);
            }

            return *this;
        }

        Variant::operator bool(void) const 
        {
            return m_base != nullptr;
        }

        Type Variant::GetType(void) const
        {
            return m_base ? m_base->GetType( ) : Type::Invalid( );
        }

        NLS::Object *Variant::GetObjectPointer(void) const
        {
            return m_base ? m_base->GetObjectPointer() : nullptr;
        }

        void* Variant::GetRawPointer(void) const
        {
            if (!m_base)
                return nullptr;
            // A pointer variant stores the pointer value; GetPtr() returns its address.
            if (GetType().IsPointer())
                return *static_cast<void**>(m_base->GetPtr());
            return m_base->GetPtr();
        }

        ArrayWrapper Variant::GetArray(void) const
        {
            return m_base ? m_base->GetArray( ) : ArrayWrapper( );
        }

        int Variant::ToInt(void) const
        {
            return m_base ? m_base->ToInt( ) : int( );
        }

        bool Variant::ToBool(void) const
        {
            return m_base ? m_base->ToBool( ) : bool( );
        }

        float Variant::ToFloat(void) const
        {
            return m_base ? m_base->ToFloat( ) : float( );
        }

        double Variant::ToDouble(void) const
        {
            return m_base ? m_base->ToDouble( ) : double( );
        }

        std::string Variant::ToString(void) const
        {
            return m_base ? m_base->ToString( ) : std::string( );
        }

        Json Variant::SerializeJson(void) const
        {
            return GetType( ).SerializeJson( *this );
        }

        void Variant::Swap(Variant &other)
        {
            // The const flag describes the payload, so it has to travel with
            // it. Swapping only m_base left IsConst() describing the wrong
            // object whenever a const-bound variant traded payloads.
            std::swap( m_base, other.m_base );
            std::swap( m_isConst, other.m_isConst );
        }

        bool Variant::AssignFrom(const Variant& source)
        {
            if (m_isConst || m_base == nullptr || source.m_base == nullptr ||
                GetType() != source.GetType())
                return false;
            return m_base->AssignFrom(*source.m_base);
        }

        bool Variant::IsValid(void) const
        {
            return m_base != nullptr;
        }

        bool Variant::IsConst(void) const
        {
            return m_isConst;
        }

        bool Variant::IsArray(void) const
        {
            return m_base ? m_base->IsArray( ) : false;
        }

    void *Variant::getPtr(void) const
    {
        return m_base ? m_base->GetPtr( ) : nullptr;
    }
}
