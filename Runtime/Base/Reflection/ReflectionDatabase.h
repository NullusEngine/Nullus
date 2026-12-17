/* ----------------------------------------------------------------------------
** Copyright (c) 2016 Austin Brunkhorst, All Rights Reserved.
**
** ReflectionDatabase.h
** --------------------------------------------------------------------------*/

#pragma once

#include "BaseDef.h"
#include "TypeData.h"
#include "TypeInfo.h"

#include <deque>
#include <functional>
#include <vector>
#include <mutex>
#include <unordered_map>
#include <unordered_set>

namespace NLS::meta
{
    class NLS_BASE_API ReflectionDatabase
    {
    public:
        using MissingTypeReporter = std::function<void(const char* subject, const char* missingType)>;

        ReflectionDatabase(void);
        ReflectionDatabase(const ReflectionDatabase &) = delete;
        ReflectionDatabase &operator=(const ReflectionDatabase &) = delete;

        ~ReflectionDatabase(void);

            // A deque keeps every TypeData at a stable address. Generated
            // registration code holds `auto& type = db.types[id]` while calling
            // helpers that may allocate another type, so a reallocation here
            // would dangle that reference.
            std::deque<TypeData> types;

            // keyedIds is the single authoritative name-to-id index: lookups
            // resolve through it, and because MakeTypeKey hashes the normalized
            // name it doubles as the duplicate-name check. A parallel
            // name-keyed map here used to be written but never read.
            std::unordered_map<TypeKey, TypeID> keyedIds;
            std::unordered_map<TypeKey, std::unordered_set<TypeKey>> moduleDependencies;

            std::vector<Type> liveTypes;
            std::unordered_map<TypeKey, std::vector<TypeID>> reflectedDerived;

            std::unordered_map<std::string, Global> globals;
            
            std::unordered_map<
                std::string, 
                InvokableOverloadMap<Function>
            > globalFunctions;

            ////////////////////////////////////////////////////////////////////////
            ////////////////////////////////////////////////////////////////////////

            static ReflectionDatabase &Instance(void);
            static ReflectionDatabase *TryGet(void);

            ////////////////////////////////////////////////////////////////////////
            ////////////////////////////////////////////////////////////////////////

            TypeID AllocateType(const std::string &name);
            TypeID AllocateType(TypeKey key, const std::string &name, TypeKey ownerModuleKey = InvalidTypeKey);
            TypeID FindType(TypeKey key) const;

            // Read-only caches built once when registration closes. GetTypes()
            // hands out a reference into this list instead of copying the table.
            const std::vector<Type> &GetLiveTypes(void) const;
            const std::vector<TypeID> *FindReflectedDerived(TypeKey reflectedBaseKey) const;
            TypeID FindType(const std::string &name) const;
            unsigned GetGeneration(TypeID id) const;
            bool IsAlive(TypeID id, unsigned generation) const;
            // Fills TypeData::kind for every live type using only what the
            // reflection table itself can see: scalar/enum/array/string/
            // reference, and Struct versus Opaque for classes. Value types that
            // live above this module (Maths::Vector3 and friends) cannot be
            // named here, so a module that owns such a type declares its kind
            // through DeclareTypeKind instead.
            void ClassifyTypes();
            // Assigns the kind of one reflected type. Intended for modules that
            // own value types this module cannot reference. A type may only be
            // classified once, and only before the database is frozen.
            void DeclareTypeKind(TypeID id, TypeKind kind);
            TypeKind GetTypeKind(TypeID id) const;

            // Serialises the reflected schema to JSON. Intended for tooling
            // rather than runtime: script API manifests, documentation, and CI
            // checks that notice when a reflected surface changes. Every live
            // type appears with its kind, base classes and fields; a field lists
            // the former names it still accepts.
            std::string DumpSchemaJson() const;
            void UnloadModule(TypeKey moduleKey);
            bool TryUnloadModule(TypeKey moduleKey);
            bool CanUnloadModule(TypeKey moduleKey) const;
            void AddDependency(TypeKey ownerModuleKey, TypeKey referencedTypeKey);

            /// <summary>
            /// Closes the database for registration. Called once after
            /// ReflectionModuleRegistry::RegisterAll, which is the last time
            /// the type table may grow.
            ///
            /// The lock only ever guarded writers, and the readers in Type
            /// index `types` directly. Declaring "register then read-only"
            /// makes those reads correct without adding locks to them, and
            /// lets the remaining lookups drop their lock. No engine module
            /// or plugin can register a reflected type at runtime, so this is
            /// not a capability loss.
            /// </summary>
            void Freeze();
            [[nodiscard]] bool IsFrozen() const;

#if defined(NLS_ENABLE_TEST_HOOKS)
            /// <summary>
            /// Re-opens registration for fixture tests that exercise the
            /// unload path. Production code must never call this.
            /// </summary>
            void UnfreezeForTesting();
#endif
            Type ResolveRegisteredType(
                TypeKey ownerModuleKey,
                const char* name,
                const MissingTypeReporter& reportMissingType);
            Type ResolveRegisteredArrayFieldType(
                TypeKey ownerModuleKey,
                const char* elementName,
                const MissingTypeReporter& reportMissingType);
            Type ResolveRegisteredObjectRefFieldType(
                TypeKey ownerModuleKey,
                const char* elementName,
                const MissingTypeReporter& reportMissingType);
            Type ResolveRegisteredObjectRefArrayFieldType(
                TypeKey ownerModuleKey,
                const char* elementName,
                const MissingTypeReporter& reportMissingType);

            // Deprecated aliases kept for generated code produced before the
            // PPtr -> ObjectRef rename.
            Type ResolveRegisteredPPtrFieldType(
                TypeKey ownerModuleKey,
                const char* elementName,
                const MissingTypeReporter& reportMissingType)
            {
                return ResolveRegisteredObjectRefFieldType(ownerModuleKey, elementName, reportMissingType);
            }
            Type ResolveRegisteredPPtrArrayFieldType(
                TypeKey ownerModuleKey,
                const char* elementName,
                const MissingTypeReporter& reportMissingType)
            {
                return ResolveRegisteredObjectRefArrayFieldType(ownerModuleKey, elementName, reportMissingType);
            }

            /// <summary>
            /// Entry-wise self check for the whole registered table. Reports
            /// duplicate identities, dangling base/field types and stale
            /// slots left behind by an unloaded module. Intended for tests and
            /// startup diagnostics, not for the frame loop.
            /// </summary>
            /// <returns>Number of errors reported.</returns>
            std::size_t ValidateReflectionDatabase();

            mutable std::recursive_mutex mutex;

            ////////////////////////////////////////////////////////////////////////
            ////////////////////////////////////////////////////////////////////////

            // Function Getter, Function Setter
            template<typename GlobalType, typename GetterType, typename SetterType>
            void AddGlobal(
                const std::string &name,
                GetterType getter,
                SetterType setter,
                const MetaManager::Initializer &meta
            );

            // Function Getter, Raw Setter
            template<typename GlobalType, typename GetterType>
            void AddGlobal(
                const std::string &name,
                GetterType getter,
                GlobalType *globalSetter,
                const MetaManager::Initializer &meta
            );

            // Raw Getter, Function Setter
            template<typename GlobalType, typename SetterType>
            void AddGlobal(
                const std::string &name,
                GlobalType *globalGetter,
                SetterType setter,
                const MetaManager::Initializer &meta
            );

            // Raw Getter, Raw Setter
            template<typename GlobalType>
            void AddGlobal(
                const std::string &name,
                GlobalType *globalGetter,
                GlobalType *globalSetter,
                const MetaManager::Initializer &meta
            );

            ////////////////////////////////////////////////////////////////////////
            ////////////////////////////////////////////////////////////////////////

            template<typename FunctionType>
            void AddGlobalFunction(
                const std::string &name, 
                FunctionType globalFunction,
                const MetaManager::Initializer &meta
            );

            const Function &GetGlobalFunction(const std::string &name);

            const Function &GetGlobalFunction(
                const std::string &name, 
                const InvokableSignature &signature
            );

    private:
        void BuildReadOnlyCaches();

        TypeID m_nextID;
        // Once frozen, registration is a programming error rather than a
        // supported operation, so writers assert on it.
        bool m_frozen = false;
    };
}

#include "Impl/ReflectionDatabase.hpp"
