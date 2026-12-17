using CppAst;
using System.Collections.Concurrent;
using System.Diagnostics;
using System.Text.RegularExpressions;

internal static partial class MetaParserTool
{
    private sealed record ParseStageSample(string Header, string Stage, double Milliseconds);
    private static readonly ConcurrentBag<ParseStageSample> s_parseStageSamples = [];
    private static readonly bool s_profileParseStages = string.Equals(
        Environment.GetEnvironmentVariable("NLS_META_PARSER_PROFILE_STAGES"), "1", StringComparison.Ordinal);

    private static bool ParseStageProfilingEnabled => s_profileParseStages;

    private static void RecordParseStage(string header, string stage, TimeSpan elapsed)
    {
        if (s_profileParseStages)
            s_parseStageSamples.Add(new ParseStageSample(Path.GetFullPath(header), stage, elapsed.TotalMilliseconds));
    }

    private static void WriteParseStageProfile()
    {
        if (!s_profileParseStages || s_parseStageSamples.IsEmpty)
            return;

        var samples = s_parseStageSamples.ToArray();
        foreach (var stage in samples.GroupBy(sample => sample.Stage)
                     .Select(group => new { group.Key, Count = group.Count(), Total = group.Sum(sample => sample.Milliseconds) })
                     .OrderByDescending(group => group.Total))
        {
            Console.WriteLine(FormattableString.Invariant(
                $"[MetaParser.Profile] Stage={stage.Key}, Samples={stage.Count}, Total={stage.Total:F1}ms, Average={stage.Total / stage.Count:F1}ms"));
        }

        foreach (var header in samples.GroupBy(sample => sample.Header)
                     .Select(group => new
                     {
                         group.Key,
                         Total = group.Where(sample => sample.Stage is "CppParserTotal"
                                 or "MetaParser.VisibleTypeLookups" or "MetaParser.ReflectionExtraction")
                             .Sum(sample => sample.Milliseconds)
                     })
                     .OrderByDescending(group => group.Total).Take(10))
        {
            Console.WriteLine(FormattableString.Invariant(
                $"[MetaParser.Profile] SlowHeader={header.Key}, Total={header.Total:F1}ms"));
        }
    }

    // Matches ConfigurePlatformDefaults. A fixed-width typedef can
    // surface as the compiler's underlying spelling, and `long` is only 64-bit
    // on LP64 targets such as Linux and macOS.
    private static readonly bool s_targetLongIs64Bit = !OperatingSystem.IsWindows();

    private static List<ReflectTypeInfo> ParseHeaderWithCppAst(
        string rootDir, string headerPath, PrecompileParams config, List<CppSourceFile>? sourceFiles)
    {
        var options = CreateOptions(config);
        if (s_profileParseStages)
            options.ParseStageObserver = (stage, elapsed) => RecordParseStage(headerPath, stage, elapsed);
        options.AutoSquashTypedef = false;
        options.CollectSourceFiles = sourceFiles is not null;
        // The generated translation unit also includes the engine metadata.
        // Parse it after the source so the metadata lookup sees the same types.
        options.PostHeaderText = "#if __has_include(\"Reflection/RuntimeMetaProperties.h\")\n" +
            "#include \"Reflection/RuntimeMetaProperties.h\"\n#endif\n";
        var compilation = CppParser.ParseFile(headerPath, options);
        if (compilation.HasErrors)
        {
            var errors = string.Join(Environment.NewLine, compilation.Diagnostics.Messages);
            throw new InvalidOperationException(errors);
        }
        sourceFiles?.AddRange(compilation.SourceFiles);

        var normalizedHeader = Path.GetFullPath(headerPath);
        var headerText = File.ReadAllText(normalizedHeader);
        var lookupStart = s_profileParseStages ? Stopwatch.GetTimestamp() : 0L;
        var (visibleTypes, metaPropertyTypes) = BuildVisibleTypeLookups(compilation);
        if (s_profileParseStages)
            RecordParseStage(headerPath, "MetaParser.VisibleTypeLookups", Stopwatch.GetElapsedTime(lookupStart));

        var extractionStart = s_profileParseStages ? Stopwatch.GetTimestamp() : 0L;
        var result = new List<ReflectTypeInfo>();
        foreach (var cls in EnumerateAllClasses(compilation))
        {
            var isSameHeader = IsElementFromHeader(cls, normalizedHeader) || HasAttributeFromHeader(cls, normalizedHeader, "Reflection");
            if (!cls.IsDefinition || !isSameHeader || !HasReflectionMarker(cls))
                continue;

            var fullTypeName = string.IsNullOrWhiteSpace(cls.FullName)
                ? (string.IsNullOrWhiteSpace(cls.Name) ? string.Empty : cls.Name)
                : cls.FullName;
            if (string.IsNullOrWhiteSpace(fullTypeName))
                continue;

            List<ReflectBaseInfo> bases;
            List<ReflectFieldInfo> fields;
            List<ReflectMethodInfo> methods;

            try
            {
                bases = ExtractBases(cls);
                fields = ExtractFields(cls, visibleTypes, metaPropertyTypes);
                methods = ExtractMethods(cls, visibleTypes, metaPropertyTypes);
            }
            catch (Exception ex)
            {
                if (ex is FormatException || ex is NotSupportedException)
                    throw;
                Console.Error.WriteLine($"[MetaParser] Warning: partial reflection fallback for {fullTypeName}: {ex.Message}");
                bases = TryExtract(() => ExtractBases(cls));
                fields = TryExtract(() => ExtractFields(cls, visibleTypes, metaPropertyTypes));
                methods = TryExtract(() => ExtractMethods(cls, visibleTypes, metaPropertyTypes));
            }

            var isScriptableType = HasScriptableMetadata(GetReflectionAttributes(cls, "Reflection"), "Reflection")
                || Regex.IsMatch(
                    headerText,
                    $@"\b(?:CLASS|STRUCT)\s*\([^)]*\b{Regex.Escape(cls.Name)}\b[^)]*\bScriptable\b[^)]*\)",
                    RegexOptions.CultureInvariant);

            result.Add(new ReflectTypeInfo(
                cls.Name,
                ExtractNamespace(fullTypeName, cls.Name),
                fullTypeName,
                ToGeneratedIncludePath(rootDir, normalizedHeader),
                normalizedHeader,
                bases,
                fields,
                methods,
                ExtractMetas(GetReflectionAttributes(cls, "Reflection"), "Reflection", cls, metaPropertyTypes),
                FindGeneratedBodyLineForType(normalizedHeader, cls.Name, cls.Span.Start.Offset, cls.Span.End.Offset),
                false,
                null,
                isScriptableType,
                DerivesFromEngineObject(cls, new HashSet<CppClass>(), new Dictionary<string, CppType>(StringComparer.Ordinal))));
        }

        foreach (var cppEnum in EnumerateAllEnums(compilation))
        {
            var isSameHeader = IsElementFromHeader(cppEnum, normalizedHeader) || HasAttributeFromHeader(cppEnum, normalizedHeader, "Reflection");
            if (!isSameHeader || !HasReflectionMarker(cppEnum))
                continue;

            var fullTypeName = string.IsNullOrWhiteSpace(cppEnum.FullName)
                ? (string.IsNullOrWhiteSpace(cppEnum.Name) ? string.Empty : cppEnum.Name)
                : cppEnum.FullName;
            if (string.IsNullOrWhiteSpace(fullTypeName))
                continue;

            result.Add(new ReflectTypeInfo(
                cppEnum.Name,
                ExtractNamespace(fullTypeName, cppEnum.Name),
                fullTypeName,
                ToGeneratedIncludePath(rootDir, normalizedHeader),
                normalizedHeader,
                [],
                [],
                [],
                ExtractMetas(GetReflectionAttributes(cppEnum, "Reflection"), "Reflection",
                    ExtractNamespace(fullTypeName, cppEnum.Name), metaPropertyTypes),
                null,
                true,
                cppEnum.Items.Select(static item => new ReflectEnumValueInfo(item.Name)).ToList()));
        }

        if (s_profileParseStages)
            RecordParseStage(headerPath, "MetaParser.ReflectionExtraction", Stopwatch.GetElapsedTime(extractionStart));
        return result;
    }

    private static CppParserOptions CreateOptions(PrecompileParams config)
    {
        var options = new CppParserOptions
        {
            // Reflection metadata comes from AST annotations; ordinary comments
            // are not consumed by MetaParser.
            ParseComments = false,
            ParseSignaturesOnly = true,
            ParseTokenAttributes = false,
            ParseSystemIncludes = false
        };
        ConfigurePlatformDefaults(options, config);

        foreach (var includeDir in config.IncludeDirs.Where(static value => !string.IsNullOrWhiteSpace(value)).Distinct())
            options.IncludeFolders.Add(Path.GetFullPath(includeDir));

        var normalizedSystemIncludes = config.SystemIncludeDirs.Where(static value => !string.IsNullOrWhiteSpace(value)).Select(Path.GetFullPath).Distinct().ToList();
        // libclang shipped through the NuGet runtime does not always inherit the
        // distribution compiler's GCC include search path on Linux (notably on
        // WSL images with multiple GCC versions). Keep the generated absolute
        // system include directories explicit for every host platform.
        foreach (var systemIncludeDir in normalizedSystemIncludes)
            options.SystemIncludeFolders.Add(systemIncludeDir);

        foreach (var define in config.Defines.Where(static value => !string.IsNullOrWhiteSpace(value)).Distinct())
            options.Defines.Add(define);

        var compilerArgs = new List<string>();
        if (!string.IsNullOrWhiteSpace(config.CompilerTarget))
            compilerArgs.Add($"--target={config.CompilerTarget}");

        if (!string.IsNullOrWhiteSpace(config.ResourceDir))
        {
            compilerArgs.Add("-resource-dir");
            compilerArgs.Add(config.ResourceDir);
        }

        if (!string.IsNullOrWhiteSpace(config.Sysroot))
        {
            if (OperatingSystem.IsMacOS())
            {
                compilerArgs.Add("-isysroot");
                compilerArgs.Add(config.Sysroot);
            }
            else
            {
                compilerArgs.Add("--sysroot");
                compilerArgs.Add(config.Sysroot);
            }
        }

        foreach (var systemIncludeDir in normalizedSystemIncludes)
        {
            compilerArgs.Add("-isystem");
            compilerArgs.Add(systemIncludeDir);
        }

        compilerArgs.AddRange(config.CompilerOptions.Where(static value => !string.IsNullOrWhiteSpace(value)));
        foreach (var arg in compilerArgs)
            options.AdditionalArguments.Add(arg);

        return options;
    }

    private static void ConfigurePlatformDefaults(CppParserOptions options, PrecompileParams config)
    {
        if (OperatingSystem.IsWindows())
        {
            options.ConfigureForWindowsMsvc(CppTargetCpu.X86_64);
            return;
        }

        options.TargetCpu = CppTargetCpu.X86_64;
        options.TargetVendor = "pc";
        options.TargetSystem = OperatingSystem.IsMacOS() ? "darwin" : "linux";
        options.TargetAbi = OperatingSystem.IsMacOS() ? string.Empty : "gnu";

        if (!string.IsNullOrWhiteSpace(config.CompilerTarget))
        {
            var parts = config.CompilerTarget.Split('-', StringSplitOptions.RemoveEmptyEntries);
            if (parts.Length >= 3)
            {
                options.TargetVendor = parts[1];
                options.TargetSystem = parts[2];
                options.TargetAbi = parts.Length >= 4 ? string.Join('-', parts.Skip(3)) : string.Empty;
            }
        }
    }

    private static IEnumerable<CppClass> EnumerateAllClasses(CppCompilation compilation)
    {
        foreach (var cls in compilation.Classes)
            yield return cls;
        foreach (var ns in compilation.Namespaces)
            foreach (var cls in EnumerateNamespaceClasses(ns))
                yield return cls;
    }

    private static IEnumerable<CppEnum> EnumerateAllEnums(CppCompilation compilation)
    {
        foreach (var cppEnum in compilation.Enums)
            yield return cppEnum;
        foreach (var ns in compilation.Namespaces)
            foreach (var cppEnum in EnumerateNamespaceEnums(ns))
                yield return cppEnum;
        foreach (var cls in EnumerateAllClasses(compilation))
            foreach (var cppEnum in EnumerateClassEnums(cls))
                yield return cppEnum;
    }

    private static (
        IReadOnlyDictionary<string, List<string>> VisibleTypes,
        IReadOnlyDictionary<string, List<string>> MetaPropertyTypes)
        BuildVisibleTypeLookups(CppCompilation compilation)
    {
        var visibleTypes = new Dictionary<string, List<string>>(StringComparer.Ordinal);
        var metaPropertyTypes = new Dictionary<string, List<string>>(StringComparer.Ordinal);
        var visited = new HashSet<CppClass>(ReferenceEqualityComparer.Instance);

        foreach (var cls in EnumerateAllClasses(compilation))
        {
            AddVisibleType(visibleTypes, cls.Name, cls.FullName);
            if (!cls.IsDefinition || !HasReflectionMarker(cls))
                continue;

            visited.Clear();
            if (DerivesFromMetaProperty(cls, visited))
                AddVisibleType(metaPropertyTypes, cls.Name, cls.FullName);
        }

        foreach (var cppEnum in EnumerateAllEnums(compilation))
            AddVisibleType(visibleTypes, cppEnum.Name, cppEnum.FullName);

        return (visibleTypes, metaPropertyTypes);
    }

    private static bool DerivesFromMetaProperty(CppClass cls, HashSet<CppClass> visited)
    {
        if (!visited.Add(cls))
            return false;

        foreach (var baseType in cls.BaseTypes)
        {
            if (baseType.Visibility is CppVisibility.Public or CppVisibility.Default &&
                baseType.Type.GetCanonicalType() is CppClass baseClass &&
                (baseClass.FullName == "NLS::meta::MetaProperty" || DerivesFromMetaProperty(baseClass, visited)))
            {
                return true;
            }
        }
        return false;
    }

    // Inspect the actual C++ base chain, including non-reflected template
    // intermediates, so derived Object types receive their generated bridge.
    private static CppType ResolveTemplateType(CppType type, IReadOnlyDictionary<string, CppType> bindings)
    {
        var seen = new HashSet<string>(StringComparer.Ordinal);
        type = type.GetCanonicalType();
        while (true)
        {
            var name = type switch
            {
                CppTemplateParameterType parameter => parameter.Name,
                CppUnexposedType unexposed => unexposed.Name,
                _ => string.Empty
            };
            if (string.IsNullOrEmpty(name) || !seen.Add(name) || !bindings.TryGetValue(name, out var replacement))
                return type;
            type = replacement.GetCanonicalType();
        }
    }

    private static Dictionary<string, CppType> BindTemplateArguments(
        CppClass specialization, IReadOnlyDictionary<string, CppType> bindings)
    {
        var result = new Dictionary<string, CppType>(bindings, StringComparer.Ordinal);
        foreach (var argument in specialization.TemplateSpecializedArguments)
        {
            if (argument.ArgKind != CppTemplateArgumentKind.AsType ||
                argument.SourceParam is not CppTemplateParameterType parameter)
                continue;
            result[parameter.Name] = ResolveTemplateType(argument.ArgAsType, bindings);
        }
        return result;
    }

    // An unreflected C++ intermediary does not own metadata, but the nearest
    // reflected base on each public path still contributes inherited fields.
    private static void CollectNearestReflectedBases(CppClass cls, HashSet<CppClass> visited,
        IReadOnlyDictionary<string, CppType> bindings, List<ReflectBaseInfo> result)
    {
        if (!visited.Add(cls))
            return;
        try
        {
            foreach (var baseType in cls.BaseTypes)
            {
                if (baseType.Visibility is not (CppVisibility.Public or CppVisibility.Default) ||
                    ResolveTemplateType(baseType.Type, bindings) is not CppClass baseClass)
                    continue;
                if (baseClass.FullName is "NLS::Object" or "NLS::NamedObject" || HasReflectionMarker(baseClass))
                {
                    result.Add(new ReflectBaseInfo(NormalizeTypeName(baseClass.FullName), baseClass.SourceFile));
                    continue;
                }
                var baseBindings = baseClass.SpecializedTemplate is null
                    ? bindings : BindTemplateArguments(baseClass, bindings);
                CollectNearestReflectedBases(baseClass, visited, baseBindings, result);
                if (baseClass.SpecializedTemplate is { } template)
                    CollectNearestReflectedBases(template, visited, baseBindings, result);
            }
        }
        finally
        {
            visited.Remove(cls);
        }
    }

    private static bool DerivesFromEngineObject(
        CppClass cls, HashSet<CppClass> visited, IReadOnlyDictionary<string, CppType> bindings)
    {
        if (!visited.Add(cls))
            return false;

        try
        {
            foreach (var baseType in cls.BaseTypes)
            {
                if (baseType.Visibility is not (CppVisibility.Public or CppVisibility.Default) ||
                    ResolveTemplateType(baseType.Type, bindings) is not CppClass baseClass)
                    continue;

                var baseBindings = baseClass.SpecializedTemplate is null
                    ? bindings : BindTemplateArguments(baseClass, bindings);
                if (baseClass.FullName is "NLS::Object" or "NLS::NamedObject" ||
                    DerivesFromEngineObject(baseClass, visited, baseBindings))
                    return true;

                if (baseClass.SpecializedTemplate is not { } template)
                    continue;
                if (DerivesFromEngineObject(template, visited, baseBindings))
                    return true;
            }
            return false;
        }
        finally
        {
            visited.Remove(cls);
        }
    }

    private static void AddVisibleType(Dictionary<string, List<string>> result, string name, string fullName)
    {
        if (string.IsNullOrWhiteSpace(name) || string.IsNullOrWhiteSpace(fullName))
            return;

        if (!result.TryGetValue(name, out var names))
        {
            names = [];
            result[name] = names;
        }

        if (!names.Contains(fullName, StringComparer.Ordinal))
            names.Add(fullName);
    }

    private static IEnumerable<CppClass> EnumerateNamespaceClasses(CppNamespace ns)
    {
        foreach (var cls in ns.Classes)
            yield return cls;
        foreach (var child in ns.Namespaces)
            foreach (var cls in EnumerateNamespaceClasses(child))
                yield return cls;
    }

    private static IEnumerable<CppEnum> EnumerateNamespaceEnums(CppNamespace ns)
    {
        foreach (var cppEnum in ns.Enums)
            yield return cppEnum;
        foreach (var child in ns.Namespaces)
            foreach (var cppEnum in EnumerateNamespaceEnums(child))
                yield return cppEnum;
    }

    private static IEnumerable<CppEnum> EnumerateClassEnums(CppClass cls)
    {
        foreach (var cppEnum in cls.Enums)
            yield return cppEnum;
        foreach (var child in cls.Classes)
            foreach (var cppEnum in EnumerateClassEnums(child))
                yield return cppEnum;
    }

    private static bool IsElementFromHeader(CppElement element, string normalizedHeader)
    {
        var sourceFileRaw = element.SourceFile ?? string.Empty;
        return !string.IsNullOrWhiteSpace(sourceFileRaw)
               && string.Equals(Path.GetFullPath(sourceFileRaw), normalizedHeader, PathComparison);
    }

    private static bool HasAttributeFromHeader(ICppAttributeContainer container, string normalizedHeader, string marker)
        => GetReflectionAttributeElements(container, marker).Any(attribute => IsElementFromHeader(attribute.Element, normalizedHeader));

    private static bool HasReflectionMarker(CppClass cls)
    {
        var hasAttribute = cls.Attributes.Any(IsReflectionAttribute);
#pragma warning disable CS0618
        var hasTokenAttribute = cls.TokenAttributes.Any(IsReflectionAttribute);
#pragma warning restore CS0618
        var hasMetaAttribute = cls.MetaAttributes.MetaList.Any(IsReflectionMetaAttribute);
        return hasAttribute || hasTokenAttribute || hasMetaAttribute;
    }

    private static bool HasReflectionMarker(CppEnum cppEnum)
    {
        var hasAttribute = cppEnum.Attributes.Any(IsReflectionAttribute);
#pragma warning disable CS0618
        var hasTokenAttribute = cppEnum.TokenAttributes.Any(IsReflectionAttribute);
#pragma warning restore CS0618
        var hasMetaAttribute = cppEnum.MetaAttributes.MetaList.Any(IsReflectionMetaAttribute);
        return hasAttribute || hasTokenAttribute || hasMetaAttribute;
    }

    private static bool HasPropertyMarker(CppField field)
        => GetMacroReflectionAttributes(field, "Property").Count > 0;

    private static bool HasFunctionMarker(CppFunction function)
        => GetMacroReflectionAttributes(function, "Function").Count > 0;

}
