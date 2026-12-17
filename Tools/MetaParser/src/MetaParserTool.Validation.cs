using System.Text.RegularExpressions;

internal static partial class MetaParserTool
{
    private static void ValidateReflectTypes(IReadOnlyList<ReflectTypeInfo> types, ReflectionTypeCatalog catalog)
    {
        foreach (var type in types)
        {
            foreach (var field in type.Fields)
                ValidateFieldType(type, field, catalog.SupportedTypeNames);
        }
    }

    private static Dictionary<string, string> ReadRuntimeReflectionHeaders(string rootDir)
    {
        var headers = new Dictionary<string, string>(PathComparer);
        var runtimeRoot = Path.Combine(rootDir, "Runtime");
        if (!Directory.Exists(runtimeRoot))
            return headers;

        foreach (var headerPath in Directory.EnumerateFiles(runtimeRoot, "*.*", SearchOption.AllDirectories)
                     .Where(path => string.Equals(Path.GetExtension(path), ".h", StringComparison.OrdinalIgnoreCase)
                                 || string.Equals(Path.GetExtension(path), ".hpp", StringComparison.OrdinalIgnoreCase)))
        {
            var headerText = File.ReadAllText(headerPath);
            if (ContainsReflectedDeclaration(headerText))
                headers.Add(Path.GetFullPath(headerPath), headerText);
        }

        return headers;
    }

    private static List<string> RequiredCatalogHeaders(
        PreparedTarget target, ParseBatch parsed, HashSet<string> pending,
        IReadOnlyList<ReflectTypeInfo> types, string[] extensions, ReflectionTypeCatalog catalog)
    {
        var sources = parsed.Sources.Select(source => source.Path).ToHashSet(PathComparer);
        var bases = parsed.Types.Values.SelectMany(group => group).SelectMany(type => type.Bases).Distinct().ToArray();

        // Unqualified lookup depends on global ambiguity. Without a complete inclusion graph
        // (for example an uncached parse), preserve the full catalog as well.
        if (parsed.Types.Keys.Any(header => !sources.Contains(header))
            || bases.Select(info => info.TypeName).Concat(extensions).Any(name => !name.Contains("::", StringComparison.Ordinal)))
            return pending.ToList();

        var candidates = new HashSet<string>(PathComparer);
        foreach (var parent in bases)
        {
            if (!string.IsNullOrWhiteSpace(parent.SourceFilePath))
            {
                if (pending.Contains(parent.SourceFilePath))
                    candidates.Add(parent.SourceFilePath);
            }
            else if (!catalog.ReflectedBaseTypeNames.ContainsKey(NormalizeTypeName(parent.TypeName)))
            {
                candidates.UnionWith(pending.Where(sources.Contains));
            }
        }

        // Forward declarations and editor registrations can name types outside the include graph.
        var missing = extensions.Where(name => !catalog.ReflectedBaseTypeNames.ContainsKey(name))
            .Select(ExtractSimpleClassName).ToHashSet(StringComparer.Ordinal);
        foreach (var field in types.SelectMany(type => type.Fields))
        {
            if (IsSupportedReflectionFieldType(field.TypeName, catalog.SupportedTypeNames, out _))
                continue;
            var name = NormalizePropertyTypeName(field.TypeName);
            while (TryGetArrayElementType(name, out var item))
                name = NormalizePropertyTypeName(item);
            if (TryGetObjectRefElementType(name, out var reference))
                name = NormalizePropertyTypeName(reference);
            missing.Add(ExtractSimpleClassName(name));
        }
        if (missing.Count > 0)
        {
            foreach (var name in missing)
            {
                var matches = pending.Where(header => target.RuntimeHeaders[header].Contains(name, StringComparison.Ordinal)).ToList();
                var included = matches.Where(sources.Contains).ToList();
                candidates.UnionWith(included.Count > 0 ? included : matches);
            }
            // A macro may construct the name. Only Clang can decide whether a declaration is active.
            if (candidates.Count == 0)
                return pending.ToList();
        }
        return candidates.ToList();
    }

    private static ReflectionTypeCatalog BuildReflectionTypeCatalog(
        string rootDir,
        IReadOnlyList<ReflectTypeInfo> types,
        IReadOnlyDictionary<string, string> runtimeHeaders,
        IReadOnlyDictionary<string, List<ReflectTypeInfo>> parsedHeaders)
    {
        var catalog = new ReflectionTypeCatalog();
        var reflectedTypes = new List<ReflectTypeInfo>();

        foreach (var builtinTypeName in BuiltinTypeNames)
            catalog.SupportedTypeNames.Add(builtinTypeName);

        catalog.SupportedTypeNames.Add("std::string");
        AddSupportedReflectionType(catalog, "NLS::Object");
        AddSupportedReflectionType(catalog, "NLS::NamedObject");
        catalog.ReflectedDirectBaseTypeNames["NLS::NamedObject"] = ["NLS::Object"];

        foreach (var objectRefTargetTypeName in BuildSupportedObjectRefTargetTypeNames(rootDir))
            AddSupportedReflectionType(catalog, objectRefTargetTypeName);

        foreach (var type in types)
        {
            AddSupportedReflectionType(catalog, type.QualifiedName);
            reflectedTypes.Add(type);
        }

        foreach (var (headerPath, headerText) in runtimeHeaders)
        {
            foreach (var externalTypeName in ExtractExternalReflectionTypeNames(headerText))
                AddSupportedReflectionType(catalog, externalTypeName);

            if (!parsedHeaders.TryGetValue(headerPath, out var headerTypes))
                continue;
            foreach (var reflectedType in headerTypes)
            {
                AddSupportedReflectionType(catalog, reflectedType.QualifiedName);
                reflectedTypes.Add(reflectedType);
            }
        }

        foreach (var reflectedType in MergeReflectTypes(reflectedTypes))
            catalog.ReflectedDirectBaseTypeNames[reflectedType.QualifiedName] = BuildReflectedBaseTypeNames(reflectedType, catalog);

        return catalog;
    }

    private static HashSet<string> BuildSupportedObjectRefTargetTypeNames(string rootDir)
    {
        var supportedTypeNames = new HashSet<string>(StringComparer.Ordinal);
        var objectRefResourceTypesPath = Path.Combine(rootDir, "Runtime", "Engine", "Serialize", "ObjectRefResourceTypes.h");
        if (!File.Exists(objectRefResourceTypesPath))
            return supportedTypeNames;

        var headerText = StripCommentsAndDisabledPreprocessorBlocks(File.ReadAllText(objectRefResourceTypesPath));
        var targetsMacro = Regex.Match(
            headerText,
            @"#define\s+NLS_ENGINE_SERIALIZE_OBJECT_REF_RESOURCE_TARGETS\s*\(\s*APPLY\s*\)(?<body>(?:\s*\\\s*\r?\n\s*APPLY\s*\((?:\\\s*\r?\n|[^\r\n)])*\))+)",
            RegexOptions.Multiline);
        if (!targetsMacro.Success)
            throw new InvalidOperationException(
                $"Failed to parse NLS_ENGINE_SERIALIZE_OBJECT_REF_RESOURCE_TARGETS from '{objectRefResourceTypesPath}'.");

        foreach (Match target in Regex.Matches(targetsMacro.Groups["body"].Value, @"APPLY\s*\(\s*(?<type>[^,\)]+)\s*,"))
            AddSupportedReflectionType(supportedTypeNames, target.Groups["type"].Value.Trim());

        if (supportedTypeNames.Count == 0)
        {
            throw new InvalidOperationException(
                $"NLS_ENGINE_SERIALIZE_OBJECT_REF_RESOURCE_TARGETS in '{objectRefResourceTypesPath}' did not contain any APPLY target entries.");
        }

        return supportedTypeNames;
    }

    private static void AddSupportedReflectionType(HashSet<string> supportedTypeNames, string qualifiedName)
    {
        supportedTypeNames.Add(qualifiedName);
        if (qualifiedName.StartsWith("NLS::", StringComparison.Ordinal))
            supportedTypeNames.Add(qualifiedName["NLS::".Length..]);
    }

    private static void AddSupportedReflectionType(ReflectionTypeCatalog catalog, string qualifiedName)
    {
        AddSupportedReflectionType(catalog.SupportedTypeNames, qualifiedName);
        AddReflectedTypeName(catalog.ReflectedBaseTypeNames, qualifiedName);
    }

    private static void ValidateFieldType(ReflectTypeInfo ownerType, ReflectFieldInfo field, HashSet<string> supportedTypeNames)
    {
        if (IsSupportedReflectionFieldType(field.TypeName, supportedTypeNames, out var reason))
            return;

        throw new InvalidOperationException(
            $"Unsupported reflected field type '{field.TypeName}' for '{ownerType.QualifiedName}.{field.Name}'. {reason}");
    }

    private static bool IsSupportedReflectionFieldType(string typeName, HashSet<string> supportedTypeNames, out string reason)
    {
        var normalizedTypeName = NormalizePropertyTypeName(typeName);
        if (string.IsNullOrWhiteSpace(normalizedTypeName))
        {
            reason = "Type name is empty after normalization.";
            return false;
        }

        if (ContainsUnsupportedReflectionType(normalizedTypeName))
        {
            reason = "This type category is not supported by the reflection system.";
            return false;
        }

        if (normalizedTypeName.Contains('*', StringComparison.Ordinal))
        {
            reason = "Pointer properties must stay in explicit external bindings or be adapted through a supported reflected value type.";
            return false;
        }

        if (TryGetArrayElementType(normalizedTypeName, out var elementTypeName))
        {
            if (IsSupportedReflectionFieldType(elementTypeName, supportedTypeNames, out reason))
                return true;

            reason = $"Array element type '{elementTypeName}' is not reflectable. {reason}";
            return false;
        }

        if (TryGetObjectRefElementType(normalizedTypeName, out var objectRefElementTypeName))
        {
            if (IsSupportedObjectRefTargetType(objectRefElementTypeName, supportedTypeNames))
            {
                reason = string.Empty;
                return true;
            }

            reason = $"ObjectRef object references require a supported external editor Object target type; '{objectRefElementTypeName}' is not in the registered ObjectRef target set.";
            return false;
        }

        if (supportedTypeNames.Contains(normalizedTypeName))
        {
            reason = string.Empty;
            return true;
        }

        reason = "The exact type is not registered for reflection. Add reflection support for this type instead of adapting it implicitly.";
        return false;
    }

    private static bool TryGetArrayElementType(string typeName, out string elementTypeName)
    {
        if (!typeName.EndsWith('>'))
        {
            elementTypeName = string.Empty;
            return false;
        }

        string prefix;
        if (typeName.StartsWith("NLS::Array<", StringComparison.Ordinal))
            prefix = "NLS::Array<";
        else if (typeName.StartsWith("std::vector<", StringComparison.Ordinal))
            prefix = "std::vector<";
        else if (typeName.StartsWith("Array<", StringComparison.Ordinal))
            prefix = "Array<";
        else if (typeName.StartsWith("vector<", StringComparison.Ordinal))
            prefix = "vector<";
        else
        {
            elementTypeName = string.Empty;
            return false;
        }

        elementTypeName = typeName[prefix.Length..^1].Trim();
        return !string.IsNullOrWhiteSpace(elementTypeName);
    }

    private static bool TryGetObjectRefElementType(string typeName, out string elementTypeName)
    {
        // `Serialize` was flattened into NLS::Engine, so reflected spellings no longer
        // carry the extra namespace segment. Old prefixes stay accepted for any
        // header that has not been migrated yet.
        const string ObjectRefPrefix = "NLS::Engine::ObjectRef<";
        const string LegacyPPtrPrefix = "NLS::Engine::PPtr<";
        const string OldObjectRefPrefix = "NLS::Engine::Serialize::ObjectRef<";
        const string OldPPtrPrefix = "NLS::Engine::Serialize::PPtr<";

        var objectRef = typeName.StartsWith(ObjectRefPrefix, StringComparison.Ordinal)
            || typeName.StartsWith(OldObjectRefPrefix, StringComparison.Ordinal);
        var legacyPPtr = typeName.StartsWith(LegacyPPtrPrefix, StringComparison.Ordinal)
            || typeName.StartsWith(OldPPtrPrefix, StringComparison.Ordinal);
        if ((!objectRef && !legacyPPtr) || !typeName.EndsWith('>'))
        {
            elementTypeName = string.Empty;
            return false;
        }

        var prefixLength = typeName.StartsWith(ObjectRefPrefix, StringComparison.Ordinal)
            ? ObjectRefPrefix.Length
            : typeName.StartsWith(OldObjectRefPrefix, StringComparison.Ordinal)
                ? OldObjectRefPrefix.Length
                : typeName.StartsWith(LegacyPPtrPrefix, StringComparison.Ordinal)
                    ? LegacyPPtrPrefix.Length
                    : OldPPtrPrefix.Length;
        elementTypeName = typeName[prefixLength..^1].Trim();
        return !string.IsNullOrWhiteSpace(elementTypeName);
    }

    private static bool IsSupportedObjectRefTargetType(string typeName, HashSet<string> supportedTypeNames)
    {
        var normalizedTypeName = NormalizePropertyTypeName(typeName);
        return supportedTypeNames.Contains(normalizedTypeName);
    }
}
