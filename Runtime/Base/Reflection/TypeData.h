/* ----------------------------------------------------------------------------
** Copyright (c) 2016 Austin Brunkhorst, All Rights Reserved.
**
** TypeData.h
** --------------------------------------------------------------------------*/

#pragma once

#include "BaseDef.h"
#include "TypeKey.h"
#include "TypeKind.h"
#include "MetaManager.h"

#include "Constructor.h"
#include "Destructor.h"

#include "Field.h"
#include "Global.h"
#include "FunctionFieldGetter.h"
#include "FunctionFieldSetter.h"

#include "Method.h"
#include "Function.h"

#include "Enum.h"
#include "EnumContainer.h"

namespace NLS::meta
{
    class ReflectionDatabase;

    struct NLS_BASE_API TypeData
    {
        bool isEnum : 1;
        bool isPrimitive : 1;
        bool isSigned : 1;
        bool isFloatingPoint : 1;
        bool isPointer : 1;
        bool isClass : 1;
        bool isObject : 1 = false;

        // sizeof of the registered C++ type, filled at registration. Consumers
        // use it to pick a scalar width instead of parsing the type name.
        // An array handle shares this TypeData and reports the element size;
        // a pointer type reports the pointer size.
        std::uint32_t size = 0u;

        MetaManager meta;

        TypeKey key = InvalidTypeKey;
        unsigned generation = 0;
        std::string name;
        TypeKey ownerModuleKey = InvalidTypeKey;
        TypeKey reflectedBaseKey = InvalidTypeKey;
        const void* (*castToReflectedBase)(const void*, bool isObjectPointer) = nullptr;
        // Native numeric types install their own checked JSON conversion when
        // registered, so consumers do not need a per-type dispatch table.
        Variant (*readNumericJson)(const Json&) = nullptr;
        Json (*writeNumericJson)(const Variant&) = nullptr;
        Json (*writeStringJson)(const Variant&) = nullptr;
        Variant (*readStringJson)(const Json&) = nullptr;

        // Shared classification, filled once after every module has finished
        // Define. Consumers project it onto their own richer enum instead of
        // re-deriving the answer from the type name each time.
        TypeKind kind = TypeKind::Unknown;

        // Filled once in ClassifyTypes, after every module has defined its
        // types, so consumers never rebuild these lists. allBases is
        // breadth-first and already includes the ReflectionBase fallback edge.
        std::vector<Type> allBases;
        bool allBasesBuilt = false;
        std::vector<Field> allFields;
        std::vector<Function> allStaticMethods;
        bool allFieldsBuilt = false;
        bool allStaticMethodsBuilt = false;

        // "Array<...>" spelling of this type's name, built once when the
        // classification runs. An array is not a separate entry in the table --
        // it is this same TypeData viewed through a handle that sets the array
        // flag -- so GetName() cannot compose it per call without allocating.
        std::string arrayName;

        // enum type
        Enum enumeration;

        // class type
        Type::Set baseClasses;
        Type::Set derivedClasses;

        Constructor arrayConstructor;
        Destructor destructor;

        std::unordered_map<
            InvokableSignature,
            Constructor
        > constructors;

        std::unordered_map<
            InvokableSignature,
            Constructor
        > dynamicConstructors;

        std::vector<Field> fields;
        std::vector<Global> staticFields;

        std::unordered_map<
            std::string,
            InvokableOverloadMap<Method>
        > methods;

        std::unordered_map<
            std::string,
            InvokableOverloadMap<Function>
        > staticMethods;

        ///////////////////////////////////////////////////////////////////
        ///////////////////////////////////////////////////////////////////

        TypeData(void);
        TypeData(const std::string &name);
        TypeData(TypeKey key, const std::string &name, TypeKey ownerModuleKey);
        TypeData(TypeData &&) noexcept = default;
        TypeData &operator=(const TypeData &) = delete;
        TypeData &operator=(TypeData &&) noexcept = default;

        void ResetForUnload(void);

        void LoadBaseClasses(
            ReflectionDatabase &db,
            TypeID thisType,
            const std::initializer_list<Type> &classes
        );

        ///////////////////////////////////////////////////////////////////
        ///////////////////////////////////////////////////////////////////

        template<typename ClassType, bool IsDynamic, bool IsWrapped, typename ...Args>
        void AddConstructor(
            const MetaManager::Initializer &meta
        );

        template<typename ClassType>
        void SetArrayConstructor(void);

        const Constructor &GetConstructor(
            const InvokableSignature &signature
        );

        const Constructor &GetDynamicConstructor(
            const InvokableSignature &signature
        );

        ///////////////////////////////////////////////////////////////////
        ///////////////////////////////////////////////////////////////////

        template<typename ClassType>
        void SetDestructor(void);

        ///////////////////////////////////////////////////////////////////
        ///////////////////////////////////////////////////////////////////

        // Method Getter, Method Setter
            template<typename ClassType, typename FieldType, typename GetterReturnType, typename SetterArgumentType>
            void AddField(
                const std::string &name,
                GetterReturnType (ClassType::*methodGetter)(void),
                void (ClassType::*methodSetter)(SetterArgumentType),
                const MetaManager::Initializer &meta
            );

            // Const Method Getter, Method Setter
            template<typename ClassType, typename FieldType, typename GetterReturnType, typename SetterArgumentType>
            void AddField(
                const std::string &name,
                GetterReturnType (ClassType::*methodGetter)(void) const,
                void (ClassType::*methodSetter)(SetterArgumentType),
                const MetaManager::Initializer &meta
            );

            // Method Getter, Field Setter
            template<typename ClassType, typename FieldType, typename GetterReturnType>
            void AddField(
                const std::string &name,
                GetterReturnType (ClassType::*methodGetter)(void),
                typename FieldSetter<ClassType, FieldType, false>::Signature fieldSetter,
                const MetaManager::Initializer &meta
            );

            // Const Method Getter, Field Setter
            template<typename ClassType, typename FieldType, typename GetterReturnType>
            void AddField(
                const std::string &name,
                GetterReturnType (ClassType::*methodGetter)(void) const,
                typename FieldSetter<ClassType, FieldType, false>::Signature fieldSetter,
                const MetaManager::Initializer &meta
            );

            // Field Getter, Method Setter
            template<typename ClassType, typename FieldType, typename SetterArgumentType>
            void AddField(
                const std::string &name,
                typename FieldGetter<ClassType, FieldType, false>::Signature fieldGetter,
                void (ClassType::*methodSetter)(SetterArgumentType),
                const MetaManager::Initializer &meta
            );

            // Field Getter, Field Setter
            template<typename ClassType, typename FieldType>
            void AddField(
                const std::string &name,
                typename FieldGetter<ClassType, FieldType, false>::Signature fieldGetter,
                typename FieldSetter<ClassType, FieldType, false>::Signature fieldSetter,
                const MetaManager::Initializer &meta
            );

            // External Function Getter, External Function Setter
            template<typename ClassType, typename FieldType, typename GetterReturnType, typename SetterArgumentType>
            void AddField(
                const std::string &name,
                GetterReturnType (*functionGetter)(const ClassType &),
                void (*functionSetter)(ClassType &, SetterArgumentType),
                const MetaManager::Initializer &meta
            );

            // External Mutable Function Getter, External Function Setter
            template<typename ClassType, typename FieldType, typename GetterReturnType, typename SetterArgumentType>
            void AddField(
                const std::string &name,
                GetterReturnType (*functionGetter)(ClassType &),
                void (*functionSetter)(ClassType &, SetterArgumentType),
                const MetaManager::Initializer &meta
            );

            const Field &GetField(const std::string &name) const;
            void OverrideLastFieldTypes(Type fieldType, Type classType);

            ///////////////////////////////////////////////////////////////////
            ///////////////////////////////////////////////////////////////////

            // Method Getter, Method Setter
            template<typename ClassType, typename FieldType, typename GetterType, typename SetterType>
            void AddStaticField(
                const std::string &name,
                GetterType getter,
                SetterType setter,
                const MetaManager::Initializer &meta
            );

            // Method Getter, Field Setter
            template<typename ClassType, typename FieldType, typename GetterType>
            void AddStaticField(
                const std::string &name,
                GetterType getter,
                FieldType *fieldSetter,
                const MetaManager::Initializer &meta
            );

            // Field Getter, Method Setter
            template<typename ClassType, typename FieldType, typename SetterType>
            void AddStaticField(
                const std::string &name,
                FieldType *fieldGetter,
                SetterType setter,
                const MetaManager::Initializer &meta
            );

            // Field Getter, Field Setter
            template<typename ClassType, typename FieldType>
            void AddStaticField(
                const std::string &name,
                FieldType *fieldGetter,
                FieldType *fieldSetter,
                const MetaManager::Initializer &meta
            );

            const Global &GetStaticField(const std::string &name) const;

            ///////////////////////////////////////////////////////////////////
            ///////////////////////////////////////////////////////////////////

            template<typename MethodType>
            void AddMethod(
                const std::string &name,
                MethodType method,
                const MetaManager::Initializer &meta
            );

            const Method &GetMethod(
                const std::string &name
            );

            const Method &GetMethod(
                const std::string &name,
                const InvokableSignature &signature
            );

            ///////////////////////////////////////////////////////////////////
            ///////////////////////////////////////////////////////////////////

            template<
                typename ClassType,
                typename FunctionType
            >
            void AddStaticMethod(
                const std::string &name,
                FunctionType function,
                const MetaManager::Initializer &meta
            );

            const Function &GetStaticMethod(
                const std::string &name
            );

            const Function &GetStaticMethod(
                const std::string &name,
                const InvokableSignature &signature
            );

            ///////////////////////////////////////////////////////////////////
            ///////////////////////////////////////////////////////////////////

            template<typename EnumType>
            void SetEnum(
                const std::string &name,
                const typename EnumContainer<EnumType>::Initializer &initalizer
            );
    };
}

#include "Impl/TypeData.hpp"
