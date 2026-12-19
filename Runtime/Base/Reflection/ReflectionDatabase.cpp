/* ----------------------------------------------------------------------------
** Copyright (c) 2016 Austin Brunkhorst, All Rights Reserved.
**
** ReflectionDatabase.cpp
** --------------------------------------------------------------------------*/

#include "Precompiled.h"

#include "ReflectionDatabase.h"

#include "ReflectionModule.h"
#include "ReflectionDiagnostics.h"
#include "JsonConfig.h"
#include "RuntimeMetaProperties.h"
#include "Object.h"
#include "Type.h"

#include "MetaGenerated.h"

#define REGISTER_NATIVE_TYPE(type)                                      \
    {                                                                   \
        auto id = AllocateType(MakeTypeKey( #type ), #type );           \
        auto &handle = types[ id ];                                     \
                                                                        \
        TypeInfo<type>::Register( id, handle, true );                   \
    }                                                 \

#define REGISTER_NATIVE_TYPE_VARIANTS(type) \
    REGISTER_NATIVE_TYPE( type )            \
    REGISTER_NATIVE_TYPE( type* )           \
    REGISTER_NATIVE_TYPE( const type* )     \

#define REGISTER_NATIVE_TYPE_VARIANTS_W_ARRAY(type)         \
    REGISTER_NATIVE_TYPE_VARIANTS( type )                   \
    types[ NLS_TYPEIDOF( type ) ].SetArrayConstructor<type>( ); \

namespace NLS::meta
{
    namespace
    {
        ReflectionDatabase *gReflectionDatabaseInstance = nullptr;

    }

    ReflectionDatabase::ReflectionDatabase(void)
        : types( 1 )
        , m_nextID( 1 )
    {
        gReflectionDatabaseInstance = this;
        NLS_META_GENERATED_LINK_FUNCTION();

            types[ InvalidTypeID ].name = "UNKNOWN";

            // register all of the native type variants explicity, before
            // anything else
            REGISTER_NATIVE_TYPE_VARIANTS( void );
            REGISTER_NATIVE_TYPE_VARIANTS_W_ARRAY( signed char );
            REGISTER_NATIVE_TYPE_VARIANTS_W_ARRAY( unsigned char );
            REGISTER_NATIVE_TYPE_VARIANTS_W_ARRAY( short );
            REGISTER_NATIVE_TYPE_VARIANTS_W_ARRAY( unsigned short );
            REGISTER_NATIVE_TYPE_VARIANTS_W_ARRAY( int );
            REGISTER_NATIVE_TYPE_VARIANTS_W_ARRAY( unsigned int );
            REGISTER_NATIVE_TYPE_VARIANTS_W_ARRAY( int64_t );
            REGISTER_NATIVE_TYPE_VARIANTS_W_ARRAY( uint64_t );
            REGISTER_NATIVE_TYPE_VARIANTS_W_ARRAY( bool );
            REGISTER_NATIVE_TYPE_VARIANTS_W_ARRAY( float );
            REGISTER_NATIVE_TYPE_VARIANTS_W_ARRAY( double );
            REGISTER_NATIVE_TYPE_VARIANTS_W_ARRAY( std::string );
            REGISTER_NATIVE_TYPE_VARIANTS( NLS::Object );
            REGISTER_NATIVE_TYPE_VARIANTS( NLS::NamedObject );
            types[ NLS_TYPEIDOF( NLS::NamedObject ) ].LoadBaseClasses(
                *this,
                NLS_TYPEIDOF( NLS::NamedObject ),
                { NLS_TYPEOF( NLS::Object ) }
            );

            auto &stringType = types[ NLS_TYPEIDOF( std::string ) ];

            // explicitly add default constructors for string

            stringType.AddConstructor<std::string, false, false>( { } );
            stringType.AddConstructor<std::string, false, true>( { } );

            // Register user-defined reflection types discovered by static registrars.
        ReflectionModuleRegistry::RegisterAll(*this);

        // Every type now has its final fields, base classes and enum container,
        // so the shared classification can run exactly once. Modules that own
        // value types this module cannot name already declared theirs during
        // registration; ClassifyTypes leaves those alone.
        ClassifyTypes();

        // Registration is complete. From here on the table is read-only.
        Freeze();
    }

        ///////////////////////////////////////////////////////////////////////

        void ReflectionDatabase::Freeze()
        {
            std::scoped_lock lock(mutex);
            BuildReadOnlyCaches();
            m_frozen = true;
        }

        bool ReflectionDatabase::IsFrozen() const
        {
            // Flipped once, under the writer lock, before any runtime caller
            // can observe the database as ready.
            return m_frozen;
        }

#if defined(NLS_ENABLE_TEST_HOOKS)
        void ReflectionDatabase::UnfreezeForTesting()
        {
            std::scoped_lock lock(mutex);
            m_frozen = false;
        }
#endif

        ///////////////////////////////////////////////////////////////////////

        ReflectionDatabase::~ReflectionDatabase(void) { }

        ///////////////////////////////////////////////////////////////////////

        ReflectionDatabase &ReflectionDatabase::Instance(void)
        {
            static ReflectionDatabase instance;

            return instance;
        }

        ReflectionDatabase *ReflectionDatabase::TryGet(void)
        {
            return gReflectionDatabaseInstance;
        }

        ///////////////////////////////////////////////////////////////////////

        TypeID ReflectionDatabase::AllocateType(const std::string &name)
        {
            return AllocateType(MakeTypeKey(name.c_str( )), name);
        }

        TypeID ReflectionDatabase::AllocateType(TypeKey key, const std::string &name, TypeKey ownerModuleKey)
        {
            std::scoped_lock lock(mutex);
            NLS_ASSERT(!m_frozen,
                "Reflection types cannot be registered after the database is frozen."
            );

            if (key == InvalidTypeKey)
                key = MakeTypeKey(name.c_str( ));

            if (auto search = keyedIds.find(key); search != keyedIds.end( ))
                return InvalidTypeID;

            // keyedIds is the only name index: MakeTypeKey hashes the normalized name,
            // so it already rejects a duplicate name. A second string-keyed map here
            // was written on every registration but never read by FindType.

            // Reuse a slot an unloaded module left behind so TypeIDs stop
            // growing without bound across reload cycles. ResetForUnload
            // already bumped the generation and cleared the identity, so reusing
            // the index cannot alias a Type value that is still alive.
            for (TypeID id = 1; id < types.size( ); ++id)
            {
                auto &slot = types[ id ];
                if (slot.key != InvalidTypeKey)
                    continue;

                slot = TypeData{ key, name, ownerModuleKey };
                keyedIds[ key ] = id;
                return id;
            }

            types.emplace_back(key, name, ownerModuleKey);

            auto id = m_nextID++;

            keyedIds[ key ] = id;

            return id;
        }

        TypeID ReflectionDatabase::FindType(TypeKey key) const
        {
            // Once frozen nothing mutates keyedIds, so a reader needs no lock.
            // During registration this still takes the writer lock.
            if (m_frozen)
            {
                const auto search = keyedIds.find(key);
                return search != keyedIds.end() ? search->second : InvalidTypeID;
            }

            std::scoped_lock lock(mutex);
            auto search = keyedIds.find(key);
            return search != keyedIds.end( ) ? search->second : InvalidTypeID;
        }

        TypeID ReflectionDatabase::FindType(const std::string &name) const
        {
            return FindType(MakeTypeKey(name.c_str( )));
        }

        void ReflectionDatabase::ClassifyTypes()
        {            std::scoped_lock lock(mutex);
            NLS_ASSERT(!m_frozen,
                "Reflection types are classified before the database is frozen."
            );

            // Native identities are looked up once, so the loop below compares
            // registered ids instead of spelling out type names per entry.
            const TypeID boolId = NLS_TYPEIDOF( bool );
            const TypeID stringId = NLS_TYPEIDOF( std::string );

            // This module can only name the kinds it can see. Value types that
            // live above NLS_Base (Maths::Vector3, Maths::Color, ...) stay
            // Unknown here and are declared by the module that owns them through
            // DeclareTypeKind. Everything below is decided from the reflection
            // table alone: flags, the enum container and whether any fields
            // exist to nest.
            for (TypeID id = 1; id < types.size( ); ++id)
            {
                auto &type = types[ id ];
                if (type.key == InvalidTypeKey || type.kind != TypeKind::Unknown)
                    continue;

                if (type.isPointer)
                {
                    type.kind = TypeKind::ObjectReference;
                }
                else if (type.isEnum)
                {
                    type.kind = TypeKind::Enum;
                }
                else if (type.isPrimitive)
                {
                    if (id == boolId)
                        type.kind = TypeKind::Bool;
                    else if (type.isFloatingPoint)
                        type.kind = TypeKind::Float;
                    else if (type.isSigned)
                        type.kind = TypeKind::SignedInteger;
                    else
                        type.kind = TypeKind::UnsignedInteger;
                }
                else if (id == stringId)
                {
                    type.kind = TypeKind::String;
                }

                else if (type.isClass || !type.baseClasses.empty( ))
                {
                    // A class that declares fields nests and is walked; one that
                    // does not (Object, GameObject, Component) is an opaque
                    // handle that consumers must not try to expand.
                    type.kind = type.fields.empty( ) && type.staticFields.empty( )
                        ? TypeKind::Opaque
                        : TypeKind::Struct;
                }
            }

            // An array shares this TypeData with its element and differs only by
            // the handle's array flag, so the decorated spelling cannot be built
            // on demand: GetName() returns a reference and the read path is
            // lock-free after Freeze. Build it here, once, while the table is
            // still writable.
            for (TypeID id = 1; id < types.size( ); ++id)
            {
                auto &type = types[ id ];
                if (type.key == InvalidTypeKey)
                    continue;
                type.arrayName = "Array<" + type.name + ">";
            }
        }

        void ReflectionDatabase::DeclareTypeKind(TypeID id, TypeKind kind)
        {
            std::scoped_lock lock(mutex);
            NLS_ASSERT(!m_frozen,
                "Reflection type kinds cannot be declared after the database is frozen."
            );
            if (id < 1 || id >= types.size( ))
                return;
            auto &type = types[ id ];
            if (type.key == InvalidTypeKey)
                return;
            NLS_ASSERT(type.kind == TypeKind::Unknown || type.kind == kind,
                "DeclareTypeKind must not contradict the kind already assigned."
            );
            type.kind = kind;
        }

        const std::vector<Type> &ReflectionDatabase::GetLiveTypes(void) const
        {
            return liveTypes;
        }

        const std::vector<TypeID> *ReflectionDatabase::FindReflectedDerived(const TypeKey reflectedBaseKey) const
        {
            const auto found = reflectedDerived.find(reflectedBaseKey);
            return found != reflectedDerived.end() ? &found->second : nullptr;
        }

        void ReflectionDatabase::BuildReadOnlyCaches()
        {
            reflectedDerived.clear();
            liveTypes.clear();
            liveTypes.reserve(types.size());
            for (TypeID id = 1; id < types.size(); ++id)
            {
                auto &type = types[id];
                if (type.key == InvalidTypeKey)
                    continue;
                liveTypes.emplace_back(id);
                if (type.reflectedBaseKey != InvalidTypeKey)
                    reflectedDerived[type.reflectedBaseKey].push_back(id);
            }

            // Do not call Type methods here: they resolve the database through
            // Instance(), which is still constructing during the initial Freeze.
            // Fields, static methods and ancestors build lazily on first use,
            // after construction has completed.
        }

        TypeKind ReflectionDatabase::GetTypeKind(TypeID id) const
        {
            if (id < 1 || id >= types.size( ))
                return TypeKind::Unknown;
            return types[ id ].kind;
        }

        std::string ReflectionDatabase::DumpSchemaJson() const
        {
            using native_json = Json::native_type;

            native_json root = native_json::object();
            root["schemaVersion"] = 1;
            native_json typeList = native_json::array();

            for (TypeID id = 1; id < types.size( ); ++id)
            {
                const auto &type = types[ id ];
                // Unloaded modules keep their slot with the identity cleared;
                // they are not part of any consumer's schema.
                if (type.key == InvalidTypeKey)
                    continue;

                native_json entry = native_json::object();
                entry["id"] = static_cast<uint32_t>(id);
                entry["name"] = type.name;
                entry["kind"] = TypeKindName(type.kind);
                entry["isEnum"] = type.isEnum;
                entry["isPointer"] = type.isPointer;

                if (!type.baseClasses.empty( ))
                {
                    native_json bases = native_json::array();
                    for (const auto &base : type.baseClasses)
                        if (base.IsValid( ))
                            bases.push_back(base.GetName( ));
                    entry["bases"] = std::move(bases);
                }

                if (!type.fields.empty( ))
                {
                    native_json fields = native_json::array();
                    for (const auto &field : type.fields)
                    {
                        native_json fieldEntry = native_json::object();
                        fieldEntry["name"] = field.GetName( );
                        fieldEntry["type"] = field.GetType( ).IsValid( )
                            ? field.GetType( ).GetName( )
                            : std::string( );
                        fieldEntry["readOnly"] = field.IsReadOnly( );

                        // The names a renamed field still loads from. They live
                        // on the field as metadata, not on the type.
                        if (const auto *formerly =
                                field.GetMeta( ).GetProperty<FormerlySerializedAs>( );
                            formerly != nullptr && !formerly->name.empty( ))
                        {
                            fieldEntry["formerlySerializedAs"] = formerly->name;
                        }

                        fields.push_back(std::move(fieldEntry));
                    }
                    entry["fields"] = std::move(fields);
                }

                typeList.push_back(std::move(entry));
            }

            root["types"] = std::move(typeList);
            return Json(root).dump( );
        }

        unsigned ReflectionDatabase::GetGeneration(TypeID id) const
        {
            if (m_frozen)
                return id < types.size() ? types[id].generation : 0;

            std::scoped_lock lock(mutex);
            return id < types.size( ) ? types[ id ].generation : 0;
        }

        bool ReflectionDatabase::IsAlive(TypeID id, unsigned generation) const
        {
            if (m_frozen)
            {
                return id != InvalidTypeID && id < types.size() && types[id].generation == generation && types[id].key != InvalidTypeKey;
            }

            std::scoped_lock lock(mutex);
            return id != InvalidTypeID && id < types.size( ) && types[ id ].generation == generation && types[ id ].key != InvalidTypeKey;
        }

        void ReflectionDatabase::UnloadModule(TypeKey moduleKey)
        {
            (void)TryUnloadModule(moduleKey);
        }

        bool ReflectionDatabase::TryUnloadModule(TypeKey moduleKey)
        {
            std::scoped_lock lock(mutex);
            if (moduleKey == InvalidTypeKey)
                return false;

            // A module that owns no reflected type needs no table rewrite, so it
            // is also safe once the database is frozen. Callers unload unknown
            // modules to clear stale registrations, and that must not trip the
            // freeze guard.
            const auto ownsTypes = [this, moduleKey]
            {
                for (TypeID id = 1; id < types.size(); ++id)
                {
                    if (types[id].ownerModuleKey == moduleKey)
                        return true;
                }
                return false;
            };
            if (!ownsTypes())
                return true;

            if (!CanUnloadModule(moduleKey))
            {
                ReflectionDiagnostics::Report(
                    ReflectionDiagnosticSeverity::Error,
                    moduleKey,
                    nullptr,
                    nullptr,
                    "module unload blocked",
                    "module still has reflected types referenced by another module"
                );
                return false;
            }

            // Unloading rewrites the table, which is illegal once frozen. It is
            // a test-only fixture path: ReflectionRuntimeCoreTests exercises the
            // unload state machine. A production build that reaches here would
            // silently corrupt the read-only contract.
            NLS_ASSERT(!m_frozen,
                "ReflectionDatabase::TryUnloadModule is test-only once the database is frozen."
            );

            for (TypeID id = 1; id < types.size( ); ++id)
            {
                auto &type = types[ id ];
                if (type.ownerModuleKey != moduleKey)
                    continue;

                keyedIds.erase(type.key);
                type.ResetForUnload( );
            }

            // Unloading invalidates every derived read cache; the next Freeze
            // (or ClassifyTypes) rebuilds them.
            liveTypes.clear();
            reflectedDerived.clear();
            for (auto &type : types)
            {
                type.allBases.clear();
                type.allBasesBuilt = false;
            }

            moduleDependencies.erase(moduleKey);
            return true;
        }

        bool ReflectionDatabase::CanUnloadModule(TypeKey moduleKey) const
        {
            std::scoped_lock lock(mutex);
            if (moduleKey == InvalidTypeKey)
                return false;

            for (const auto &[otherModuleKey, dependencies] : moduleDependencies)
            {
                if (otherModuleKey == moduleKey)
                    continue;

                for (TypeID id = 1; id < types.size( ); ++id)
                {
                    const auto &type = types[ id ];
                    if (type.ownerModuleKey != moduleKey)
                        continue;

                    if (dependencies.find(type.key) != dependencies.end( ))
                        return false;
                }
            }

            return true;
        }

        void ReflectionDatabase::AddDependency(TypeKey ownerModuleKey, TypeKey referencedTypeKey)
        {
            if (ownerModuleKey == InvalidTypeKey || referencedTypeKey == InvalidTypeKey)
                return;

            std::scoped_lock lock(mutex);
            NLS_ASSERT(!m_frozen,
                "Reflection dependencies cannot be added after the database is frozen."
            );

            moduleDependencies[ ownerModuleKey ].insert(referencedTypeKey);
        }

        Type ReflectionDatabase::ResolveRegisteredType(
            TypeKey ownerModuleKey,
            const char* name,
            const MissingTypeReporter& reportMissingType)
        {
            const auto referencedKey = MakeTypeKey(name);
            AddDependency(ownerModuleKey, referencedKey);
            const auto id = FindType(referencedKey);
            if (id != InvalidTypeID)
                return Type(id);

            if (reportMissingType)
                reportMissingType("missing referenced type", name);
            return Type::Invalid();
        }

        Type ReflectionDatabase::ResolveRegisteredArrayFieldType(
            TypeKey ownerModuleKey,
            const char* elementName,
            const MissingTypeReporter& reportMissingType)
        {
            const auto elementType = ResolveRegisteredType(ownerModuleKey, elementName, reportMissingType);
            return elementType.IsValid() ? Type(elementType.GetID(), true) : Type::Invalid();
        }

        Type ReflectionDatabase::ResolveRegisteredObjectRefFieldType(
            TypeKey ownerModuleKey,
            const char* elementName,
            const MissingTypeReporter& reportMissingType)
        {
            const auto elementType = ResolveRegisteredType(ownerModuleKey, elementName, reportMissingType);
            if (!elementType.IsValid())
                return Type::Invalid();

            const auto objectRefName = std::string("NLS::Engine::ObjectRef<") + elementName + ">";
            const auto objectRefKey = MakeTypeKey(objectRefName.c_str());
            AddDependency(ownerModuleKey, objectRefKey);
            auto objectRefId = FindType(objectRefKey);
            if (objectRefId == InvalidTypeID)
            {
                objectRefId = AllocateType(objectRefKey, objectRefName, ownerModuleKey);
            }

            return objectRefId != InvalidTypeID ? Type(objectRefId) : Type::Invalid();
        }

        Type ReflectionDatabase::ResolveRegisteredObjectRefArrayFieldType(
            TypeKey ownerModuleKey,
            const char* elementName,
            const MissingTypeReporter& reportMissingType)
        {
            const auto objectRefType = ResolveRegisteredObjectRefFieldType(ownerModuleKey, elementName, reportMissingType);
            return objectRefType.IsValid() ? Type(objectRefType.GetID(), true) : Type::Invalid();
        }

        ///////////////////////////////////////////////////////////////////////

        std::size_t ReflectionDatabase::ValidateReflectionDatabase()
        {
            std::scoped_lock lock(mutex);

            std::size_t errorCount = 0;
            const auto report = [this, &errorCount](const TypeData& type, const char* subject, const std::string& message)
            {
                ++errorCount;
                ReflectionDiagnostics::Report(
                    ReflectionDiagnosticSeverity::Error,
                    type.ownerModuleKey,
                    "",
                    type.name.c_str(),
                    subject,
                    message.c_str());
            };

            std::unordered_map<TypeKey, TypeID> seenKeys;
            std::unordered_map<std::string, TypeID> seenNames;

            for (TypeID id = 1; id < types.size(); ++id)
            {
                const auto& type = types[id];

                // Stale slot: ResetForUnload clears the key.
                if (type.key == InvalidTypeKey)
                {
                    if (!type.name.empty())
                        report(type, "unloaded type retains its name", type.name);
                    continue;
                }

                if (const auto keyOwner = seenKeys.find(type.key); keyOwner != seenKeys.end())
                    report(type, "duplicate type key", "TypeID " + std::to_string(keyOwner->second));
                else
                    seenKeys.emplace(type.key, id);

                if (const auto nameOwner = seenNames.find(type.name); nameOwner != seenNames.end())
                    report(type, "duplicate type name", "TypeID " + std::to_string(nameOwner->second));
                else
                    seenNames.emplace(type.name, id);

                for (const auto& base : type.baseClasses)
                {
                    if (!base.IsValid() || base.GetID() >= types.size())
                        report(type, "dangling base class", base.GetName());
                }

                for (const auto& field : type.fields)
                {
                    const auto fieldType = field.GetType();
                    if (!fieldType.IsValid())
                    {
                        report(type, "unresolved field type", type.name + "." + field.GetName());
                        continue;
                    }

                    // An array field points at an element slot; the element must
                    // itself be registered.
                    const auto elementType = fieldType.IsArray() ? fieldType.GetArrayType() : fieldType;
                    if (elementType.IsValid() && elementType.GetID() >= types.size())
                        report(type, "field element out of range", type.name + "." + field.GetName());
                }

                for (const auto& staticField : type.staticFields)
                {
                    if (!staticField.GetType().IsValid() || staticField.GetType().GetID() >= types.size())
                        report(type, "dangling static field type", type.name + "." + staticField.GetName());
                }

                // A component type must be constructible through reflection:
                // GameObject::AddComponent builds one from the type alone, so a
                // component declared without a default constructor fails every
                // add path. The check is scoped to components on purpose --
                // GameObject and Scene also derive from Object but are created by
                // factories that supply their name and owner, so they legitimately
                // have no reflected constructor.
                const auto componentKey = MakeTypeKey("NLS::Engine::Component");
                if (const auto componentId = keyedIds.find(componentKey); componentId != keyedIds.end())
                {
                    const bool derivesFromComponent =
                        Type(id).DerivesFrom(Type(componentId->second));
                    if (derivesFromComponent && type.dynamicConstructors.empty() && type.constructors.empty())
                    {
                        report(type, "component has no reflected constructor",
                            "AddComponent cannot instantiate it; give it a default constructor");
                    }
                }
            }

            return errorCount;
        }

        ///////////////////////////////////////////////////////////////////////

        const Function &ReflectionDatabase::GetGlobalFunction(
            const std::string &name
        )
        {
            const auto entry = globalFunctions.find(name);
            if (entry == globalFunctions.end() || entry->second.empty())
                return Function::Invalid();

            return entry->second.begin()->second;
        }

        ///////////////////////////////////////////////////////////////////////

    const Function &ReflectionDatabase::GetGlobalFunction(
        const std::string &name,
        const InvokableSignature &signature
    )
    {
        const auto entry = globalFunctions.find(name);
        if (entry == globalFunctions.end())
            return Function::Invalid();

        const auto search = entry->second.find(signature);
        if (search == entry->second.end())
            return Function::Invalid();

        return search->second;
    }
}
