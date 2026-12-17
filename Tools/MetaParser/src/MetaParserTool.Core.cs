using System.Linq;
using System.Globalization;
using System.Text;
using System.Text.RegularExpressions;
using CppAst;
internal static partial class MetaParserTool
{
    private static readonly HashSet<string> UnsupportedMethodNames = new(StringComparer.Ordinal)
    {
        "typeof",
        "NLS_TYPEOF",
        "typeidof",
        "NLS_TYPEIDOF",
        "decltypeof",
        "NLS_DECLTYPEOF",
        "GENERATED_BODY"
    };

    private static readonly HashSet<string> BuiltinTypeNames = new(StringComparer.Ordinal)
    {
        "void",
        "bool",
        "char",
        "signed char",
        "unsigned char",
        "short",
        "unsigned short",
        "int",
        "unsigned int",
        "long",
        "unsigned long",
        "long long",
        "unsigned long long",
        "float",
        "double",
        "long double",
        "size_t",
        "std::size_t",
        "uint8_t",
        "uint16_t",
        "uint32_t",
        "uint64_t",
        "int8_t",
        "int16_t",
        "int32_t",
        "int64_t"
    };

    private static readonly string[] RootQualifiedNamespaceSegments =
    {
        "meta",
        "Maths",
        "Render",
        "Core",
        "Engine",
        "Platform",
        "UI",
        "Time",
        "Debug"
    };

    private static string DescribeHeaderParseRoutes(string headerText)
    {
        var routes = new List<string>();

        if (ContainsGeneratedBody(headerText)
            || headerText.Contains("CLASS(", StringComparison.Ordinal)
            || headerText.Contains("STRUCT(", StringComparison.Ordinal)
            || headerText.Contains("ENUM(", StringComparison.Ordinal)
            || headerText.Contains("PROPERTY(", StringComparison.Ordinal)
            || headerText.Contains("FUNCTION(", StringComparison.Ordinal))
        {
            routes.Add("cppast");
        }

        if (routes.Count == 0)
            routes.Add("none");

        return string.Join(", ", routes);
    }

    private static IEnumerable<ReflectTypeInfo> ParseHeader(
        string rootDir, string headerPath, PrecompileParams config, List<CppSourceFile>? sourceFiles = null)
        => MergeReflectTypes(ParseHeaderWithCppAst(rootDir, headerPath, config, sourceFiles));

    private static List<ReflectTypeInfo> MergeReflectTypes(IEnumerable<ReflectTypeInfo> types)
    {
        var merged = new Dictionary<string, ReflectTypeInfo>(StringComparer.Ordinal);

        foreach (var type in types.Where(static type => !string.IsNullOrWhiteSpace(type.QualifiedName)))
        {
            if (!merged.TryGetValue(type.QualifiedName, out var existing))
            {
                merged[type.QualifiedName] = type with
                {
                    Bases = type.Bases.DistinctBy(static baseInfo => baseInfo.TypeName).ToList(),
                    Fields = type.Fields.DistinctBy(static field => field.Name).ToList(),
                    Methods = type.Methods.DistinctBy(static method => $"{method.IsStatic}:{method.Name}:{method.PointerExpression}").ToList(),
                    TypeMetas = (type.TypeMetas ?? []).DistinctBy(static meta => $"{meta.PropertyTypeName}:{meta.InitializerArguments}").ToList(),
                    EnumValues = (type.EnumValues ?? []).DistinctBy(static value => value.Name).ToList(),
                    IsScriptable = type.IsScriptable
                };
                continue;
            }

            merged[type.QualifiedName] = existing with
            {
                Bases = existing.Bases.Concat(type.Bases)
                    .DistinctBy(static baseInfo => baseInfo.TypeName)
                    .ToList(),
                Fields = existing.Fields.Concat(type.Fields)
                    .DistinctBy(static field => field.Name)
                    .ToList(),
                Methods = existing.Methods.Concat(type.Methods)
                    .DistinctBy(static method => $"{method.IsStatic}:{method.Name}:{method.PointerExpression}")
                    .ToList(),
                TypeMetas = (existing.TypeMetas ?? []).Concat(type.TypeMetas ?? [])
                    .DistinctBy(static meta => $"{meta.PropertyTypeName}:{meta.InitializerArguments}")
                    .ToList(),
                IsEnum = existing.IsEnum || type.IsEnum,
                EnumValues = (existing.EnumValues ?? []).Concat(type.EnumValues ?? [])
                    .DistinctBy(static value => value.Name)
                    .ToList(),
                IsScriptable = existing.IsScriptable || type.IsScriptable,
                IsEngineObject = existing.IsEngineObject || type.IsEngineObject
            };
        }

        return merged.Values.ToList();
    }

    private static bool ContainsReflectedDeclaration(string text)
    {
        var reflectedText = StripCommentsAndDisabledPreprocessorBlocks(text);
        return ContainsGeneratedBody(reflectedText)
               || reflectedText.Contains("CLASS(", StringComparison.Ordinal)
               || reflectedText.Contains("STRUCT(", StringComparison.Ordinal)
               || reflectedText.Contains("ENUM(", StringComparison.Ordinal)
               || reflectedText.Contains("PROPERTY(", StringComparison.Ordinal)
               || reflectedText.Contains("FUNCTION(", StringComparison.Ordinal)
               || reflectedText.Contains("NLS_META_EXTERNAL_TYPE_NAME(", StringComparison.Ordinal);
    }

    private static IEnumerable<string> ExtractExternalReflectionTypeNames(string text)
    {
        foreach (Match match in Regex.Matches(
                     StripCommentsAndDisabledPreprocessorBlocks(text),
                     @"\bNLS_META_EXTERNAL_TYPE_NAME\s*\(([^)]*)\)",
                     RegexOptions.CultureInvariant))
        {
            var typeName = NormalizePropertyTypeName(match.Groups[1].Value);
            if (!string.IsNullOrWhiteSpace(typeName))
                yield return typeName;
        }
    }

    private static string StripCommentsAndDisabledPreprocessorBlocks(string text)
    {
        if (string.IsNullOrEmpty(text))
            return string.Empty;

        return StripDisabledIfZeroBlocks(StripCommentsAndStrings(text));
    }

    private static string StripCommentsAndStrings(string text)
    {
        var result = new StringBuilder(text.Length);
        var inLineComment = false;
        var inBlockComment = false;
        var inString = false;
        var inRawString = false;
        string rawStringTerminator = string.Empty;
        char stringDelimiter = '\0';

        for (var index = 0; index < text.Length; ++index)
        {
            var current = text[index];
            var next = index + 1 < text.Length ? text[index + 1] : '\0';

            if (inLineComment)
            {
                if (current == '\r' || current == '\n')
                {
                    inLineComment = false;
                    result.Append(current);
                }
                continue;
            }

            if (inBlockComment)
            {
                if (current == '*' && next == '/')
                {
                    inBlockComment = false;
                    ++index;
                }
                else if (current == '\r' || current == '\n')
                {
                    result.Append(current);
                }
                continue;
            }

            if (inRawString)
            {
                if (current == '\r' || current == '\n')
                    result.Append(current);
                if (!string.IsNullOrEmpty(rawStringTerminator) &&
                    index + rawStringTerminator.Length <= text.Length &&
                    string.Compare(text, index, rawStringTerminator, 0, rawStringTerminator.Length, StringComparison.Ordinal) == 0)
                {
                    index += rawStringTerminator.Length - 1;
                    inRawString = false;
                    rawStringTerminator = string.Empty;
                }
                continue;
            }

            if (inString)
            {
                if (current == '\r' || current == '\n')
                    result.Append(current);
                if (current == '\\' && next != '\0')
                {
                    ++index;
                    continue;
                }
                if (current == stringDelimiter)
                    inString = false;
                continue;
            }

            if (current == 'R' && next == '"')
            {
                var delimiterEnd = text.IndexOf('(', index + 2);
                if (delimiterEnd >= 0)
                {
                    var delimiter = text.Substring(index + 2, delimiterEnd - (index + 2));
                    rawStringTerminator = ")" + delimiter + "\"";
                    inRawString = true;
                    index = delimiterEnd;
                    continue;
                }
            }

            if (current == '/' && next == '/')
            {
                inLineComment = true;
                ++index;
                continue;
            }

            if (current == '/' && next == '*')
            {
                inBlockComment = true;
                ++index;
                continue;
            }

            if (current == '"' || current == '\'')
            {
                inString = true;
                stringDelimiter = current;
            }

            result.Append(current);
        }

        return result.ToString();
    }

    private static string StripDisabledIfZeroBlocks(string text)
    {
        var lines = text.Replace("\r\n", "\n", StringComparison.Ordinal).Split('\n');
        var result = new StringBuilder(text.Length);
        var stack = new Stack<(bool ParentActive, bool BranchActive, bool AnyBranchTaken)>();
        var active = true;

        foreach (var line in lines)
        {
            var trimmed = line.TrimStart();
            if (Regex.IsMatch(trimmed, @"^#\s*if\s+0(?:\s|$)", RegexOptions.CultureInvariant))
            {
                stack.Push((active, false, false));
                active = false;
                result.AppendLine();
                continue;
            }

            if (Regex.IsMatch(trimmed, @"^#\s*if(?:\s|$)", RegexOptions.CultureInvariant))
            {
                stack.Push((active, active, active));
                result.AppendLine();
                continue;
            }

            if (stack.Count > 0 &&
                Regex.IsMatch(trimmed, @"^#\s*elif(?:\s|$)", RegexOptions.CultureInvariant))
            {
                var state = stack.Pop();
                var branchActive = state.ParentActive && !state.AnyBranchTaken && !IsDisabledElifDirective(trimmed);
                stack.Push((state.ParentActive, branchActive, state.AnyBranchTaken || branchActive));
                active = branchActive;
                result.AppendLine();
                continue;
            }

            if (stack.Count > 0 &&
                Regex.IsMatch(trimmed, @"^#\s*else(?:\s|$)", RegexOptions.CultureInvariant))
            {
                var state = stack.Pop();
                var branchActive = state.ParentActive && !state.AnyBranchTaken;
                stack.Push((state.ParentActive, branchActive, true));
                active = branchActive;
                result.AppendLine();
                continue;
            }

            if (stack.Count > 0 &&
                Regex.IsMatch(trimmed, @"^#\s*endif(?:\s|$)", RegexOptions.CultureInvariant))
            {
                var state = stack.Pop();
                active = state.ParentActive;
                result.AppendLine();
                continue;
            }

            if (!active)
            {
                result.AppendLine();
                continue;
            }

            result.AppendLine(line);
        }

        return result.ToString();
    }

    private static bool IsDisabledElifDirective(string trimmedDirective)
    {
        var match = Regex.Match(trimmedDirective, @"^#\s*elif\s+(.+)$", RegexOptions.CultureInvariant);
        if (!match.Success)
            return true;

        var expression = match.Groups[1].Value.Trim();
        if (Regex.IsMatch(expression, @"^0(?:\s|$)", RegexOptions.CultureInvariant))
            return true;
        if (Regex.IsMatch(expression, @"^1(?:\s|$)", RegexOptions.CultureInvariant))
            return false;

        return false;
    }

    private static bool ContainsGeneratedBody(string text)
        => text.Contains("GENERATED_BODY(", StringComparison.Ordinal);

    private static List<string> SplitTopLevel(string text, char separator)
    {
        var result = new List<string>();
        var current = new StringBuilder();
        var parenDepth = 0;
        var angleDepth = 0;
        var braceDepth = 0;
        var bracketDepth = 0;
        var inString = false;
        char stringDelimiter = '\0';

        foreach (var ch in text)
        {
            if (inString)
            {
                current.Append(ch);
                if (ch == stringDelimiter)
                    inString = false;
                continue;
            }

            switch (ch)
            {
            case '\'':
            case '"':
                inString = true;
                stringDelimiter = ch;
                current.Append(ch);
                break;
            case '(':
                parenDepth++;
                current.Append(ch);
                break;
            case ')':
                parenDepth--;
                current.Append(ch);
                break;
            case '<':
                angleDepth++;
                current.Append(ch);
                break;
            case '>':
                if (angleDepth > 0)
                    angleDepth--;
                current.Append(ch);
                break;
            case '{':
                braceDepth++;
                current.Append(ch);
                break;
            case '}':
                braceDepth--;
                current.Append(ch);
                break;
            case '[':
                bracketDepth++;
                current.Append(ch);
                break;
            case ']':
                bracketDepth--;
                current.Append(ch);
                break;
            default:
                if (ch == separator && parenDepth == 0 && angleDepth == 0 && braceDepth == 0 && bracketDepth == 0)
                {
                    var part = current.ToString().Trim();
                    if (!string.IsNullOrWhiteSpace(part))
                        result.Add(part);
                    current.Clear();
                }
                else
                {
                    current.Append(ch);
                }
                break;
            }
        }

        var trailing = current.ToString().Trim();
        if (!string.IsNullOrWhiteSpace(trailing))
            result.Add(trailing);

        return result;
    }

    private static bool TryParseMacroInvocation(string text, out string macroName, out string macroBody)
    {
        macroName = string.Empty;
        macroBody = string.Empty;

        var trimmed = text.Trim();
        var openParenIndex = trimmed.IndexOf('(');
        if (openParenIndex <= 0 || !trimmed.EndsWith(")", StringComparison.Ordinal))
            return false;

        macroName = trimmed[..openParenIndex].Trim();
        macroBody = trimmed[(openParenIndex + 1)..^1].Trim();
        return !string.IsNullOrWhiteSpace(macroName);
    }

    private static string ExtractSimpleClassName(string fullTypeName)
    {
        var separatorIndex = fullTypeName.LastIndexOf("::", StringComparison.Ordinal);
        return separatorIndex >= 0 ? fullTypeName[(separatorIndex + 2)..] : fullTypeName;
    }

    private static List<ReflectBaseInfo> ExtractBases(CppClass cls)
    {
        var result = new List<ReflectBaseInfo>();
        foreach (var baseType in cls.BaseTypes)
        {
            try
            {
                if (baseType.Visibility != CppVisibility.Public && baseType.Visibility != CppVisibility.Default)
                    continue;

                string typeName;
                if (baseType.Type is CppClass baseClass && !string.IsNullOrWhiteSpace(baseClass.FullName))
                    typeName = NormalizeTypeName(baseClass.FullName);
                else
                    typeName = NormalizeTypeName(baseType.Type.GetDisplayName());

                if (string.IsNullOrWhiteSpace(typeName))
                    continue;

                result.Add(new ReflectBaseInfo(typeName, (baseType.Type.GetCanonicalType() as CppClass)?.SourceFile));
            }
            catch (Exception ex)
            {
                Console.Error.WriteLine($"[MetaParser] Warning: skipping base on {cls.FullName}: {ex.Message}");
            }
        }
        CollectNearestReflectedBases(cls, new HashSet<CppClass>(),
            new Dictionary<string, CppType>(StringComparer.Ordinal), result);
        return result.DistinctBy(x => x.TypeName).ToList();
    }

    private static List<ReflectFieldInfo> ExtractFields(
        CppClass cls,
        IReadOnlyDictionary<string, List<string>> visibleTypes,
        IReadOnlyDictionary<string, List<string>> metaPropertyTypes)
    {
        var result = new List<ReflectFieldInfo>();
        var accessorCandidates = ExtractAccessorCandidates(cls, visibleTypes);
        var declaredPropertyNames = new HashSet<string>(StringComparer.Ordinal);
        foreach (var field in cls.Fields)
        {
            try
            {
                var propertyAttributes = GetMacroReflectionAttributes(field, "Property");
                if (propertyAttributes.Count == 0)
                    continue;
                if (field.StorageQualifier == CppStorageQualifier.Static)
                    continue;
                if (string.IsNullOrWhiteSpace(field.Name))
                    continue;

                // A PROPERTY annotation never renames storage. The reflected
                // property is the annotated field itself, so the serialized name
                // is the real member name and DisplayName(...) owns the UI label.
                var propertyName = field.Name;
                if (!declaredPropertyNames.Add(propertyName))
                {
                    throw new FormatException(
                        $"Property '{propertyName}' is declared more than once on '{cls.FullName}'. " +
                        "Each PROPERTY declaration must annotate a unique field.");
                }

                var binding = ExtractPropertyAccessorBinding(cls.FullName, propertyName, propertyAttributes, accessorCandidates);
                if (binding is not null)
                {
                    // The generated field must use the public accessor pair even
                    // when PROPERTY annotates a private backing member.
                    result.Add(new ReflectFieldInfo(
                        propertyName,
                        binding.PropertyTypeName,
                        binding.GetterExpression,
                        binding.SetterExpression,
                        false,
                        ExtractMetas(propertyAttributes, "Property", cls, metaPropertyTypes),
                        HasScriptableMetadata(propertyAttributes, "Property")));
                    continue;
                }

                // A protected field is not directly addressable from the
                // generated registration unit. It may still declare a
                // property when a public accessor pair owns the binding.
                if (field.Visibility != CppVisibility.Public &&
                    field.Visibility != CppVisibility.Private &&
                    field.Visibility != CppVisibility.Default)
                    continue;

                var typeName = NormalizeAstMemberTypeName(field.Type, cls, visibleTypes);
                if (string.IsNullOrWhiteSpace(typeName) || ContainsUnsupportedReflectionType(typeName))
                    continue;

                var isPrivateField = field.Visibility == CppVisibility.Private ||
                                     (field.Visibility == CppVisibility.Default && cls.ClassKind == CppClassKind.Class);

                result.Add(new ReflectFieldInfo(
                    propertyName,
                    typeName,
                    $"&{cls.FullName}::{field.Name}",
                    $"&{cls.FullName}::{field.Name}",
                    isPrivateField,
                    ExtractMetas(propertyAttributes, "Property", cls, metaPropertyTypes),
                    HasScriptableMetadata(propertyAttributes, "Property")));
            }
            catch (Exception ex)
            {
                Console.Error.WriteLine($"[MetaParser] Warning: skipping field on {cls.FullName}: {ex.Message}");
                if (ex is FormatException)
                    throw;
            }
        }

        return result;
    }

    private static List<ReflectMethodInfo> ExtractMethods(
        CppClass cls,
        IReadOnlyDictionary<string, List<string>> visibleTypes,
        IReadOnlyDictionary<string, List<string>> metaPropertyTypes)
    {
        var candidateMethods = ExtractMethodCandidates(cls, visibleTypes, metaPropertyTypes);

        var inlineMethods = candidateMethods
            .Where(candidate => candidate.IsFunction)
            .Select(candidate => new ReflectMethodInfo(
                candidate.Name,
                candidate.PointerExpression,
                candidate.IsStatic,
                candidate.IsPrivate,
                candidate.ReturnTypeName,
                candidate.ParameterTypeNames,
                candidate.IsScriptable,
                candidate.MethodMetas))
            .ToList();

        var hiddenNames = cls.Functions.Select(static method => method.Name).ToHashSet(StringComparer.Ordinal);
        var inherited = new List<(CppClass Owner, MethodCandidateInfo Method)>();
        var ancestry = new HashSet<CppClass>(ReferenceEqualityComparer.Instance) { cls };

        void CollectInheritedStaticMethods(CppClass derived, HashSet<string> hidden)
        {
            foreach (var baseType in derived.BaseTypes)
            {
                if (baseType.Visibility != CppVisibility.Public && baseType.Visibility != CppVisibility.Default)
                    continue;
                if (baseType.Type.GetCanonicalType() is not CppClass specialization)
                    continue;

                var baseClass = specialization.SpecializedTemplate ?? specialization;
                if (!ancestry.Add(baseClass))
                    continue;

                var candidates = ExtractMethodCandidates(baseClass, visibleTypes, metaPropertyTypes, inheritableOnly: true);
                foreach (var candidate in candidates)
                {
                    if (candidate.IsStatic && candidate.IsInheritable && !hidden.Contains(candidate.Name))
                        inherited.Add((baseClass, candidate));
                }

                var baseHidden = new HashSet<string>(hidden, StringComparer.Ordinal);
                baseHidden.UnionWith(baseClass.Functions.Select(static method => method.Name));
                CollectInheritedStaticMethods(baseClass, baseHidden);
                ancestry.Remove(baseClass);
            }
        }

        CollectInheritedStaticMethods(cls, hiddenNames);
        foreach (var group in inherited.GroupBy(static item => item.Method.Name, StringComparer.Ordinal))
        {
            var owners = group.Select(static item => item.Owner).Distinct<CppClass>(ReferenceEqualityComparer.Instance).ToList();
            if (owners.Count > 1)
                throw new FormatException($"Inherited reflected static function '{cls.FullName}::{group.Key}' is ambiguous.");

            var owner = owners[0];
            var overloaded = owner.Functions.Count(method => method.Name == group.Key) > 1;
            foreach (var candidate in group.Select(static item => item.Method)
                         .DistinctBy(static method => method.PointerExpression))
            {
                var pointer = overloaded
                    ? candidate.PointerExpression.Replace($"&{owner.FullName}::", $"&{cls.FullName}::", StringComparison.Ordinal)
                    : $"&{cls.FullName}::{candidate.Name}";
                inlineMethods.Add(new ReflectMethodInfo(
                    candidate.Name, pointer, true, false, candidate.ReturnTypeName,
                    candidate.ParameterTypeNames, candidate.IsScriptable, candidate.MethodMetas));
            }
        }

        return inlineMethods
            .DistinctBy(static method => $"{method.IsStatic}:{method.Name}:{method.PointerExpression}")
            .ToList();
    }

    private static List<MethodCandidateInfo> ExtractMethodCandidates(
        CppClass cls,
        IReadOnlyDictionary<string, List<string>> visibleTypes,
        IReadOnlyDictionary<string, List<string>> metaPropertyTypes,
        bool inheritableOnly = false)
    {
        var methods = new List<MethodCandidateInfo>();

        foreach (var method in cls.Functions)
        {
            try
            {
                var functionAttributes = GetMacroReflectionAttributes(method, "Function");
                if (inheritableOnly && !HasMetadataToken(functionAttributes, "Function", "Inherit"))
                    continue;

                var propertyAttributes = GetMacroReflectionAttributes(method, "Property");
                if (propertyAttributes.Count > 0)
                {
                    throw new FormatException(
                        $"PROPERTY(...) may only annotate a field. " +
                        $"Declare storage on '{cls.FullName}' and bind the public accessors with " +
                        "PROPERTY(Getter(Name), Setter(Name)) on that field.");
                }

                foreach (var attribute in functionAttributes)
                {
                    foreach (var token in SplitTopLevel(StripAttributeMarker(attribute, "Function"), ','))
                    {
                        if (TryParseMacroInvocation(token, out var functionToken, out _)
                            && (string.Equals(functionToken, "Getter", StringComparison.Ordinal)
                                || string.Equals(functionToken, "Setter", StringComparison.Ordinal)))
                        {
                            throw new FormatException(
                                $"FUNCTION on '{cls.FullName}::{method.Name}' declares {functionToken}(...). " +
                                "Getter(...)/Setter(...) belong on the PROPERTY annotation of the backing field.");
                        }
                    }
                }

                var isFunction = functionAttributes.Count > 0;
                if (!isFunction)
                    continue;
                if (method.Visibility == CppVisibility.Private)
                {
                    throw new NotSupportedException(
                        "Private reflected methods are not supported. " +
                        $"Move '{cls.FullName}::{method.Name}' to public visibility or reflect the backing field directly.");
                }
                if (method.Visibility != CppVisibility.Public && method.Visibility != CppVisibility.Default)
                    continue;
                if (method.IsConstructor || method.IsDestructor)
                    continue;
                if (string.IsNullOrWhiteSpace(method.Name)
                    || method.Name.StartsWith("operator", StringComparison.Ordinal)
                    || (!isFunction && !IsBindableMethodName(method.Name)))
                {
                    continue;
                }

                var returnTypeName = NormalizeAstMemberTypeName(method.ReturnType, cls, visibleTypes);
                if (ContainsUnsupportedReflectionType(returnTypeName))
                    continue;

                var parameterTypeNames = method.Parameters
                    .Select(parameter => NormalizeAstMemberTypeName(parameter.Type, cls, visibleTypes))
                    .ToList();

                if (parameterTypeNames.Any(ContainsUnsupportedReflectionType))
                    continue;

                var signatureReturnTypeName = NormalizeAstSignatureTypeName(method.ReturnType, cls, visibleTypes);
                var signatureParameterTypeNames = method.Parameters
                    .Select(parameter => NormalizeAstSignatureTypeName(parameter.Type, cls, visibleTypes))
                    .ToList();
                var isScriptable = HasScriptableMetadata(functionAttributes, "Function");
                var isInheritable = HasMetadataToken(functionAttributes, "Function", "Inherit");
                if (isInheritable && !method.IsStatic)
                    throw new FormatException($"FUNCTION(Inherit) requires a static function on '{cls.FullName}::{method.Name}'.");

                var pointerExpression = method.IsStatic
                    ? $"static_cast<{signatureReturnTypeName} (*)({string.Join(", ", signatureParameterTypeNames)})>(&{cls.FullName}::{method.Name})"
                    : BuildMethodPointerExpression(cls.FullName, method.Name, signatureReturnTypeName, signatureParameterTypeNames, method.IsConst);
                methods.Add(new MethodCandidateInfo(
                    method.Name,
                    pointerExpression,
                    returnTypeName,
                    parameterTypeNames,
                    method.IsStatic,
                    false,
                    method.IsConst,
                    isFunction,
                    isScriptable,
                    ExtractMetas(functionAttributes, "Function", cls, metaPropertyTypes),
                    isInheritable));
            }
            catch (Exception ex)
            {
                Console.Error.WriteLine($"[MetaParser] Warning: skipping reflected method on {cls.FullName}: {ex.Message}");
                if (ex is NotSupportedException || ex is FormatException)
                    throw;
            }
        }

        return methods;
    }

    private static string NormalizeAstSignatureTypeName(CppType? type, CppClass owner, IReadOnlyDictionary<string, List<string>> visibleTypes)
    {
        var normalized = NormalizeTypeName(GetAstSignatureTypeName(type));
        if (string.IsNullOrWhiteSpace(normalized))
            return string.Empty;

        normalized = NormalizeStdTypeName(normalized);
        normalized = NormalizeFixedWidthIntegerTypeName(normalized);
        normalized = QualifyTypeNameInExpression(normalized, ExtractNamespace(owner.FullName, owner.Name), visibleTypes);

        foreach (var nestedEnum in owner.Enums)
        {
            normalized = Regex.Replace(
                normalized,
                $@"(?<![\w:]){Regex.Escape(nestedEnum.Name)}(?![\w:])",
                $"{owner.FullName}::{nestedEnum.Name}",
                RegexOptions.CultureInvariant);
        }

        normalized = Regex.Replace(normalized, @"\s+", " ", RegexOptions.CultureInvariant).Trim();
        normalized = Regex.Replace(normalized, @"\s*([&*])\s*", "$1", RegexOptions.CultureInvariant);
        return normalized;
    }

    private static string GetAstSignatureTypeName(CppType? type)
    {
        switch (type)
        {
        case null:
            return string.Empty;
        case CppQualifiedType qualified when qualified.Qualifier == CppTypeQualifier.Const:
            return $"const {GetAstSignatureTypeName(qualified.ElementType)}";
        case CppQualifiedType qualified:
            return GetAstSignatureTypeName(qualified.ElementType);
        case CppReferenceType reference:
            return $"{GetAstSignatureTypeName(reference.ElementType)}&";
        case CppPointerType pointer:
            return $"{GetAstSignatureTypeName(pointer.ElementType)}*";
        case CppTypedef typedef:
            return !string.IsNullOrWhiteSpace(typedef.FullName) ? typedef.FullName : typedef.Name;
        case CppClass cls:
            return !string.IsNullOrWhiteSpace(cls.FullName) ? cls.FullName : cls.Name;
        case CppEnum cppEnum:
            return !string.IsNullOrWhiteSpace(cppEnum.FullName) ? cppEnum.FullName : cppEnum.Name;
        case CppUnexposedType unexposed:
            return NormalizeUnexposedAstTypeName(unexposed);
        default:
            return type.GetDisplayName();
        }
    }

    private static string BuildMethodPointerExpression(
        string fullTypeName,
        string methodName,
        string returnTypeName,
        IReadOnlyList<string> parameterTypeNames,
        bool isConst)
    {
        var constSuffix = isConst ? " const" : string.Empty;
        return $"static_cast<{returnTypeName} ({fullTypeName}::*)({string.Join(", ", parameterTypeNames)}){constSuffix}>(&{fullTypeName}::{methodName})";
    }

    private static Dictionary<string, List<MethodCandidateInfo>> ExtractAccessorCandidates(
        CppClass cls,
        IReadOnlyDictionary<string, List<string>> visibleTypes)
    {
        var candidates = new Dictionary<string, List<MethodCandidateInfo>>(StringComparer.Ordinal);
        foreach (var method in cls.Functions)
        {
            if (string.IsNullOrWhiteSpace(method.Name)
                || method.IsConstructor
                || method.IsDestructor
                || method.Name.StartsWith("operator", StringComparison.Ordinal))
            {
                continue;
            }

            var returnTypeName = NormalizeAstMemberTypeName(method.ReturnType, cls, visibleTypes);
            if (ContainsUnsupportedReflectionType(returnTypeName))
                continue;

            var parameterTypeNames = method.Parameters
                .Select(parameter => NormalizeAstMemberTypeName(parameter.Type, cls, visibleTypes))
                .ToList();
            if (parameterTypeNames.Any(ContainsUnsupportedReflectionType))
                continue;

            var signatureReturnTypeName = NormalizeAstSignatureTypeName(method.ReturnType, cls, visibleTypes);
            var signatureParameterTypeNames = method.Parameters
                .Select(parameter => NormalizeAstSignatureTypeName(parameter.Type, cls, visibleTypes))
                .ToList();

            if (!candidates.TryGetValue(method.Name, out var overloads))
            {
                overloads = [];
                candidates[method.Name] = overloads;
            }

            overloads.Add(new MethodCandidateInfo(
                method.Name,
                BuildMethodPointerExpression(cls.FullName, method.Name, signatureReturnTypeName, signatureParameterTypeNames, method.IsConst),
                returnTypeName,
                parameterTypeNames,
                method.IsStatic,
                method.Visibility == CppVisibility.Private,
                method.IsConst,
                false));
        }

        return candidates;
    }

    private sealed record PropertyAccessorBinding(
        string PropertyTypeName,
        string GetterExpression,
        string SetterExpression);

    private static PropertyAccessorBinding? ExtractPropertyAccessorBinding(
        string fullTypeName,
        string propertyName,
        IEnumerable<string> propertyAttributes,
        IReadOnlyDictionary<string, List<MethodCandidateInfo>> accessorCandidates)
    {
        string? getterName = null;
        string? setterName = null;
        foreach (var attribute in propertyAttributes)
        {
            foreach (var token in SplitTopLevel(StripAttributeMarker(attribute, "Property"), ','))
            {
                if (TryParseAccessorBindingToken(token, "Getter", out var parsedGetter))
                {
                    if (getterName is not null)
                    {
                        throw new FormatException(
                            $"PROPERTY on '{fullTypeName}::{propertyName}' declares Getter(...) more than once.");
                    }
                    getterName = parsedGetter;
                }
                else if (TryParseAccessorBindingToken(token, "Setter", out var parsedSetter))
                {
                    if (setterName is not null)
                    {
                        throw new FormatException(
                            $"PROPERTY on '{fullTypeName}::{propertyName}' declares Setter(...) more than once.");
                    }
                    setterName = parsedSetter;
                }
            }
        }

        if (getterName is null && setterName is null)
            return null;

        var getter = ResolvePropertyAccessor(fullTypeName, propertyName, accessorCandidates, getterName, true);
        var getterTypeName = NormalizePropertyTypeName(getter.ReturnTypeName);
        if (string.IsNullOrWhiteSpace(getterTypeName) || getterTypeName.Contains('*', StringComparison.Ordinal))
        {
            throw new FormatException(
                $"Property '{propertyName}' on '{fullTypeName}' has unsupported accessor type '{getter.ReturnTypeName}'.");
        }

        if (setterName is null)
        {
            return new PropertyAccessorBinding(
                getterTypeName,
                getter.PointerExpression,
                $"static_cast<void ({fullTypeName}::*)({getterTypeName})>(nullptr)");
        }

        var setter = ResolvePropertyAccessor(fullTypeName, propertyName, accessorCandidates, setterName, false);
        if (!string.Equals(NormalizePropertyTypeName(setter.ParameterTypeNames[0]), getterTypeName, StringComparison.Ordinal))
        {
            throw new FormatException(
                $"Property '{propertyName}' on '{fullTypeName}' has incompatible accessor types. " +
                $"Getter returns '{getter.ReturnTypeName}', setter accepts '{setter.ParameterTypeNames[0]}'.");
        }

        return new PropertyAccessorBinding(getterTypeName, getter.PointerExpression, setter.PointerExpression);
    }

    private static bool TryParseAccessorBindingToken(string token, string macroName, out string methodName)
    {
        methodName = string.Empty;
        if (!TryParseMacroInvocation(token, out var parsedMacroName, out var macroBody)
            || !string.Equals(parsedMacroName, macroName, StringComparison.Ordinal))
        {
            return false;
        }

        var trimmed = macroBody.Trim();
        if (!IsBindableMethodName(trimmed))
        {
            throw new FormatException(
                $"{macroName} must name a member function, for example {macroName}(GetValue), got `{token.Trim()}`.");
        }

        methodName = trimmed;
        return true;
    }

    private static MethodCandidateInfo ResolvePropertyAccessor(
        string fullTypeName,
        string propertyName,
        IReadOnlyDictionary<string, List<MethodCandidateInfo>> accessorCandidates,
        string? methodName,
        bool isGetter)
    {
        var role = isGetter ? "Getter" : "Setter";
        if (methodName is null)
        {
            throw new FormatException(
                $"Property '{propertyName}' on '{fullTypeName}' declares Setter(...) without Getter(...). " +
                "A reflected property must be readable.");
        }

        if (!accessorCandidates.TryGetValue(methodName, out var overloads) || overloads.Count == 0)
        {
            throw new FormatException(
                $"Property '{propertyName}' on '{fullTypeName}' binds {role}({methodName}) but " +
                $"'{fullTypeName}::{methodName}' does not exist.");
        }

        var memberOverloads = overloads.Where(static candidate => !candidate.IsStatic).ToList();
        if (memberOverloads.Count == 0)
        {
            throw new FormatException(
                $"Property '{propertyName}' on '{fullTypeName}' binds {role}({methodName}) to a static member function. " +
                "Accessors must be non-static member functions.");
        }

        if (memberOverloads.All(static candidate => candidate.IsPrivate))
        {
            throw new NotSupportedException(
                "Private reflected accessor methods are not supported. " +
                $"Move '{fullTypeName}::{methodName}' to public visibility or reflect the backing field directly.");
        }

        var publicOverloads = memberOverloads.Where(static candidate => !candidate.IsPrivate).ToList();
        var matching = publicOverloads.Where(candidate => isGetter
            ? candidate.ParameterTypeNames.Count == 0
              && !string.IsNullOrWhiteSpace(candidate.ReturnTypeName)
              && !string.Equals(candidate.ReturnTypeName, "void", StringComparison.Ordinal)
            : candidate.ParameterTypeNames.Count == 1
              && string.Equals(NormalizePropertyTypeName(candidate.ReturnTypeName), "void", StringComparison.Ordinal))
            .ToList();

        if (matching.Count == 0)
        {
            throw new FormatException(
                $"Property '{propertyName}' on '{fullTypeName}' binds {role}({methodName}) but no public overload matches. " +
                (isGetter
                    ? "A getter must take no arguments and return a value."
                    : "A setter must take exactly one argument and return void."));
        }

        if (matching.Count > 1)
        {
            throw new FormatException(
                $"Property '{propertyName}' on '{fullTypeName}' binds {role}({methodName}) ambiguously; " +
                "the accessor must resolve to exactly one overload.");
        }

        return matching[0];
    }

    private static List<ReflectTypeMetaInfo> ExtractMetas(
        IEnumerable<string> attributes,
        string marker,
        CppClass owner,
        IReadOnlyDictionary<string, List<string>> metaPropertyTypes)
        => ExtractMetas(attributes, marker, ExtractNamespace(owner.FullName, owner.Name), metaPropertyTypes);

    private static List<ReflectTypeMetaInfo> ExtractMetas(
        IEnumerable<string> attributes,
        string marker,
        string ownerNamespace,
        IReadOnlyDictionary<string, List<string>> metaPropertyTypes)
    {
        var metas = new List<ReflectTypeMetaInfo>();
        foreach (var attribute in attributes)
        {
            foreach (var token in SplitTopLevel(StripAttributeMarker(attribute, marker), ','))
            {
                if (IsCppAstEmptyReflectionArgumentArtifact(token))
                    continue;

                var name = token;
                var arguments = string.Empty;
                if (TryParseMacroInvocation(token, out var invokedName, out var invokedArguments))
                {
                    name = invokedName;
                    arguments = invokedArguments;
                }

                // These arguments affect code generation, not runtime metadata.
                if (name is "Getter" or "Setter" or "Scriptable" ||
                    (marker == "Function" && name == "Inherit"))
                    continue;

                // The declaration side keeps the `Overlay(...)` spelling; the C++ metadata type
        // is OverlayAttribute so it cannot be confused with the editor overlay base class.
        var typeName = ResolveMetaPropertyType(AliasMetaPropertyName(name), ownerNamespace, metaPropertyTypes);
                if (typeName is null)
                {
                    if (marker is "Property" or "Function")
                        throw new FormatException(
                            $"Unsupported {marker.ToUpperInvariant()} argument `{token}`. " +
                            "Use a reflected MetaProperty type supported by this declaration.");
                    continue;
                }

                var initializer = NormalizeMetaInitializer(typeName, arguments, token);
                metas.Add(new ReflectTypeMetaInfo(typeName, initializer));
            }
        }

        return metas.Distinct().ToList();
    }

    private static string AliasMetaPropertyName(string name)
    {
        return name == "Overlay" ? "OverlayAttribute" : name;
    }

    private static string? ResolveMetaPropertyType(
        string name,
        string ownerNamespace,
        IReadOnlyDictionary<string, List<string>> metaPropertyTypes)
    {
        var simpleName = ExtractSimpleClassName(name);
        if (!metaPropertyTypes.TryGetValue(simpleName, out var candidates))
            return null;

        if (name.StartsWith("::", StringComparison.Ordinal))
            return candidates.Contains(name[2..], StringComparer.Ordinal) ? name[2..] : null;

        foreach (var scope in EnumerateNamespaceSearchOrder(ownerNamespace))
        {
            var qualifiedName = $"{scope}::{name}";
            if (candidates.Contains(qualifiedName, StringComparer.Ordinal))
                return qualifiedName;
        }

        if (candidates.Contains(name, StringComparer.Ordinal))
            return name;
        if (name != simpleName)
            return null;

        var engineName = $"NLS::meta::{name}";
        if (candidates.Contains(engineName, StringComparer.Ordinal))
            return engineName;
        if (candidates.Count == 1)
            return candidates[0];

        throw new FormatException(
            $"Metadata `{name}` is ambiguous. Qualify one of these types: {string.Join(", ", candidates.Order(StringComparer.Ordinal))}.");
    }

    private static bool HasScriptableMetadata(IEnumerable<string> attributes, string marker)
        => HasMetadataToken(attributes, marker, "Scriptable");

    private static bool HasMetadataToken(IEnumerable<string> attributes, string marker, string expected)
    {
        foreach (var attribute in attributes)
        {
            foreach (var token in SplitTopLevel(StripAttributeMarker(attribute, marker), ','))
            {
                if (string.Equals(token.Trim(), expected, StringComparison.Ordinal))
                    return true;
            }
        }
        return false;
    }

    private static bool IsCppAstEmptyReflectionArgumentArtifact(string token)
        => token.StartsWith("=", StringComparison.Ordinal) &&
           token.Contains("System.Collections.Generic.List", StringComparison.Ordinal);

    private static string NormalizeMetaInitializer(string typeName, string arguments, string token)
        => typeName switch
        {
            "NLS::meta::Range" => NormalizeRangeInitializer(arguments, token),
            "NLS::meta::Order" or "NLS::meta::Space" => NormalizeFiniteFloatInitializer(typeName, arguments, token, true),
            "NLS::meta::Min" or "NLS::meta::Max" => NormalizeFiniteFloatInitializer(typeName, arguments, token, false),
            // Overlay declarations have a fixed grammar: a malformed one is a generation
            // error, not an overlay that silently falls back to defaults.
            "NLS::meta::OverlayAttribute" => NormalizeOverlayInitializer(arguments, token),
            _ => arguments
        };

    // Overlay(WindowType, "id", named arguments...)
    //
    // The overlay attribute is initialized with named fields:
    //   displayName, ussName, defaultDisplay, defaultDockZone, defaultDockPosition,
    //   defaultDockIndex, defaultLayout, defaultSize/minSize/maxSize, priority, group.
    // Dock/layout/priority names are translated here, at generation time, so a typo fails this
    // build instead of hiding an overlay.
    //
    // The legacy positional form Overlay(WindowType, "id", dock, order, width, height[, priority])
    // is still accepted and mapped onto the same field set.
    private static string NormalizeOverlayInitializer(string arguments, string token)
    {
        var parts = SplitTopLevel(arguments, ',');
        if (parts.Count < 2)
        {
            throw new FormatException(
                $"`{token}` must declare at least a window type and an overlay id.");
        }

        var windowType = parts[0].Trim();
        if (windowType.Length == 0 || windowType.IndexOf('"') >= 0)
            throw new FormatException($"`{token}`: the first argument must be a window type name, not a string literal.");

        var id = parts[1].Trim();
        if (id.Length < 3 || id[0] != '"' || id[id.Length - 1] != '"')
            throw new FormatException($"`{token}`: the second argument must be a quoted overlay id such as \"Orientation\".");
        if (id.Substring(1, id.Length - 2).Trim().Length == 0)
            throw new FormatException($"`{token}`: the overlay id must not be empty.");

        var named = false;
        for (var i = 2; i < parts.Count; ++i)
        {
            if (IndexOfTopLevelAssignment(parts[i]) >= 0)
            {
                named = true;
                break;
            }
        }

        if (!named)
            return NormalizeLegacyOverlayInitializer(windowType, id, parts, token);

        for (var i = 2; i < parts.Count; ++i)
        {
            if (IndexOfTopLevelAssignment(parts[i]) < 0)
                throw new FormatException(
                    $"`{token}`: cannot mix positional and named Overlay arguments (`{parts[i].Trim()}`).");
        }

        // The defaults for a newly declared overlay.
        var displayName = "\"\"";
        var ussName = "\"\"";
        var defaultDisplay = true;
        var dockZone = 5;      // RightColumn
        var dockPosition = 1;  // Bottom
        var dockIndex = 2147483647;
        var layout = 4;        // Panel
        var defaultWidth = -1.0f;
        var defaultHeight = -1.0f;
        var minWidth = -1.0f;
        var minHeight = -1.0f;
        var maxWidth = -1.0f;
        var maxHeight = -1.0f;
        var priority = -100000;
        var group = "\"\"";

        for (var i = 2; i < parts.Count; ++i)
        {
            var part = parts[i];
            var assignment = IndexOfTopLevelAssignment(part);
            var key = part.Substring(0, assignment).Trim().ToLowerInvariant();
            var value = part.Substring(assignment + 1).Trim();

            switch (key)
            {
            case "displayname":
                displayName = RequireOverlayStringLiteral(value, token, "displayName");
                break;
            case "ussname":
                ussName = RequireOverlayStringLiteral(value, token, "ussName");
                break;
            case "defaultdisplay":
                defaultDisplay = ParseOverlayBool(value, token, "defaultDisplay");
                break;
            case "defaultdockzone":
                dockZone = ParseOverlayDockZone(value, token);
                break;
            case "defaultdockposition":
                dockPosition = ParseOverlayDockPosition(value, token);
                break;
            case "defaultdockindex":
                if (!int.TryParse(value, out dockIndex) || dockIndex < 0)
                    throw new FormatException($"`{token}`: defaultDockIndex must be a non-negative integer.");
                break;
            case "defaultlayout":
                layout = ParseOverlayLayout(value, token);
                break;
            case "defaultsize":
            {
                var size = ParseOverlaySize(value, token, "defaultSize");
                defaultWidth = size.Width;
                defaultHeight = size.Height;
                break;
            }
            case "minsize":
            {
                var size = ParseOverlaySize(value, token, "minSize");
                minWidth = size.Width;
                minHeight = size.Height;
                break;
            }
            case "maxsize":
            {
                var size = ParseOverlaySize(value, token, "maxSize");
                maxWidth = size.Width;
                maxHeight = size.Height;
                break;
            }
            case "defaultwidth":
                defaultWidth = ParseOverlayPositiveFloat(value, token, "defaultWidth");
                break;
            case "defaultheight":
                defaultHeight = ParseOverlayPositiveFloat(value, token, "defaultHeight");
                break;
            case "minwidth":
                minWidth = ParseOverlayPositiveFloat(value, token, "minWidth");
                break;
            case "minheight":
                minHeight = ParseOverlayPositiveFloat(value, token, "minHeight");
                break;
            case "maxwidth":
                maxWidth = ParseOverlayPositiveFloat(value, token, "maxWidth");
                break;
            case "maxheight":
                maxHeight = ParseOverlayPositiveFloat(value, token, "maxHeight");
                break;
            case "priority":
                priority = ParseOverlayPriority(value, token);
                break;
            case "group":
                group = RequireOverlayStringLiteral(value, token, "group");
                break;
            default:
                throw new FormatException(
                    $"`{token}`: unknown Overlay field `{key}`. Use displayName, ussName, defaultDisplay, " +
                    "defaultDockZone, defaultDockPosition, defaultDockIndex, defaultLayout, defaultSize, " +
                    "minSize, maxSize, defaultWidth/Height, minWidth/Height, maxWidth/Height, priority or group.");
            }
        }

        if (minWidth > 0f && maxWidth > 0f && minWidth > maxWidth)
            throw new FormatException($"`{token}`: minSize width must not exceed maxSize width.");
        if (minHeight > 0f && maxHeight > 0f && minHeight > maxHeight)
            throw new FormatException($"`{token}`: minSize height must not exceed maxSize height.");

        return BuildOverlayInitializer(windowType, id, displayName, ussName, dockZone, dockPosition,
            dockIndex, layout, defaultDisplay, defaultWidth, defaultHeight,
            minWidth, minHeight, maxWidth, maxHeight, priority, group);
    }

    private static string NormalizeLegacyOverlayInitializer(string windowType, string id, List<string> parts, string token)
    {
        if (parts.Count != 6 && parts.Count != 7)
        {
            throw new FormatException(
                $"`{token}` must be Overlay(WindowType, \"id\", dock, order, width, height[, priority]) " +
                $"or the named form. Received {parts.Count} argument(s).");
        }

        var dockZone = ParseOverlayDockZone(parts[2], token);
        if (!int.TryParse(parts[3].Trim(), out var order) || order < 0)
            throw new FormatException($"`{token}`: the order argument must be a non-negative integer.");
        var width = ParseOverlayPositiveFloat(parts[4], token, "width");
        var height = ParseOverlayPositiveFloat(parts[5], token, "height");
        var priority = 0;
        if (parts.Count == 7 && !int.TryParse(parts[6].Trim(), out priority))
            throw new FormatException($"`{token}`: the priority argument must be an integer.");

        return BuildOverlayInitializer(windowType, id, id, id, dockZone, /*dockPosition=*/0, order,
            /*layout=*/4, /*defaultDisplay=*/true, width, height,
            -1.0f, -1.0f, -1.0f, -1.0f, priority, "\"\"");
    }

    private static string BuildOverlayInitializer(string windowType, string id, string displayName,
        string ussName, int dockZone, int dockPosition, int dockIndex, int layout,
        bool defaultDisplay, float defaultWidth, float defaultHeight,
        float minWidth, float minHeight, float maxWidth, float maxHeight,
        int priority, string group)
        => $"\"{windowType}\", {id}, {displayName}, {ussName}, {dockZone}, {dockPosition}, " +
           $"{dockIndex}, {layout}, {(defaultDisplay ? "true" : "false")}, " +
           $"{FloatLiteral(defaultWidth)}, {FloatLiteral(defaultHeight)}, " +
           $"{FloatLiteral(minWidth)}, {FloatLiteral(minHeight)}, " +
           $"{FloatLiteral(maxWidth)}, {FloatLiteral(maxHeight)}, {priority}, {group}";

    private static string RequireOverlayStringLiteral(string raw, string token, string field)
    {
        var text = raw.Trim();
        if (text.Length < 2 || text[0] != '"' || text[text.Length - 1] != '"')
            throw new FormatException($"`{token}`: {field} must be a quoted string.");
        return text;
    }

    private static bool ParseOverlayBool(string raw, string token, string field)
    {
        var text = raw.Trim();
        if (bool.TryParse(text, out var value))
            return value;
        throw new FormatException($"`{token}`: {field} must be true or false.");
    }

    private static float ParseOverlayPositiveFloat(string raw, string token, string field)
    {
        if (!TryParseFiniteFloatLiteral(raw.Trim(), out var value) || value <= 0f)
            throw new FormatException($"`{token}`: {field} must be a positive number.");
        return value;
    }

    private static (float Width, float Height) ParseOverlaySize(string raw, string token, string field)
    {
        var text = raw.Trim();
        if (text.Length >= 2 && text[0] == '{' && text[text.Length - 1] == '}')
            text = text.Substring(1, text.Length - 2);
        var parts = SplitTopLevel(text, ',');
        if (parts.Count != 2 ||
            !TryParseFiniteFloatLiteral(parts[0].Trim(), out var width) || width <= 0f ||
            !TryParseFiniteFloatLiteral(parts[1].Trim(), out var height) || height <= 0f)
        {
            throw new FormatException($"`{token}`: {field} must be {{width, height}} with positive values.");
        }
        return (width, height);
    }

    private static int ParseOverlayDockZone(string raw, string token)
    {
        var value = raw.Trim().ToLowerInvariant();
        switch (value)
        {
        case "lefttoolbar":
        case "left":
            return 0;
        case "righttoolbar":
        case "right":
            return 1;
        case "toptoolbar":
        case "top":
            return 2;
        case "bottomtoolbar":
        case "bottom":
            return 3;
        case "leftcolumn":
            return 4;
        case "rightcolumn":
            return 5;
        case "floating":
            return 6;
        case "leftdynamicpanel":
            return 7;
        case "rightdynamicpanel":
            return 8;
        default:
            throw new FormatException(
                $"`{token}`: unknown dock zone `{raw}`. Use LeftToolbar, RightToolbar, TopToolbar, " +
                "BottomToolbar, LeftColumn, RightColumn, Floating, LeftDynamicPanel or RightDynamicPanel.");
        }
    }

    private static int ParseOverlayDockPosition(string raw, string token)
    {
        var value = raw.Trim().ToLowerInvariant();
        if (value == "top")
            return 0;
        if (value == "bottom")
            return 1;
        throw new FormatException($"`{token}`: defaultDockPosition must be Top or Bottom.");
    }

    private static int ParseOverlayLayout(string raw, string token)
    {
        switch (raw.Trim().ToLowerInvariant())
        {
        case "panel":
            return 4;
        case "horizontaltoolbar":
        case "horizontal":
            return 1;
        case "verticaltoolbar":
        case "vertical":
            return 2;
        default:
            throw new FormatException(
                $"`{token}`: defaultLayout must be Panel, HorizontalToolbar or VerticalToolbar.");
        }
    }

    private static int ParseOverlayPriority(string raw, string token)
    {
        if (int.TryParse(raw.Trim(), out var value))
            return value;
        switch (raw.Trim().ToLowerInvariant())
        {
        case "tools": return 0;
        case "toolcontexts": return 1;
        case "toolsettings": return 2;
        case "gridandsnap":
        case "gridsnap": return 3;
        case "drawmodes": return 5;
        case "viewoptions": return 6;
        case "search": return 11;
        case "orientation": return 12;
        case "cameras": return 13;
        case "ainavigation": return 20;
        case "lightingvisualization": return 31;
        case "pbrvalidation": return 32;
        case "lightingvisualizationcolor": return 33;
        case "clothconstraints": return 41;
        case "clothcollisions": return 42;
        case "default": return -100000;
        default:
            throw new FormatException(
                $"`{token}`: priority must be an integer or a declared OverlayPriority name.");
        }
    }

    private static int IndexOfTopLevelAssignment(string text)
    {
        var parenDepth = 0;
        var angleDepth = 0;
        var braceDepth = 0;
        var bracketDepth = 0;
        var inString = false;
        var stringDelimiter = '\0';

        for (var i = 0; i < text.Length; ++i)
        {
            var ch = text[i];
            if (inString)
            {
                if (ch == stringDelimiter)
                    inString = false;
                continue;
            }

            switch (ch)
            {
            case '\'':
            case '"':
                inString = true;
                stringDelimiter = ch;
                break;
            case '(':
                ++parenDepth;
                break;
            case ')':
                --parenDepth;
                break;
            case '<':
                ++angleDepth;
                break;
            case '>':
                --angleDepth;
                break;
            case '{':
                ++braceDepth;
                break;
            case '}':
                --braceDepth;
                break;
            case '[':
                ++bracketDepth;
                break;
            case ']':
                --bracketDepth;
                break;
            case '=':
                if (parenDepth == 0 && angleDepth == 0 && braceDepth == 0 && bracketDepth == 0)
                    return i;
                break;
            }
        }

        return -1;
    }

    private static string FloatLiteral(float value)
    {
        var text = value.ToString("R", System.Globalization.CultureInfo.InvariantCulture);
        return text.IndexOf('.') >= 0 ? text + "f" : text + ".0f";
    }

private static string NormalizeRangeInitializer(string arguments, string token)
    {
        var parts = SplitTopLevel(arguments, ',');
        if (parts.Count != 2 ||
            !TryParseFiniteFloatLiteral(parts[0], out var min) ||
            !TryParseFiniteFloatLiteral(parts[1], out var max))
        {
            throw new FormatException($"Range metadata must be Range(<finite-number>, <finite-number>), got `{token}`.");
        }

        if (min > max)
            throw new FormatException($"Range metadata min must be less than or equal to max, got `{token}`.");

        return $"{FormatFloatInitializer(min)}, {FormatFloatInitializer(max)}";
    }

    private static string NormalizeFiniteFloatInitializer(
        string typeName,
        string arguments,
        string token,
        bool requireNonNegative)
    {
        var name = ExtractSimpleClassName(typeName);
        if (!TryParseFiniteFloatLiteral(arguments, out var value))
            throw new FormatException($"{name} metadata must be {name}(<finite-number>), got `{token}`.");

        if (requireNonNegative && value < 0.0f)
            throw new FormatException($"{name} metadata must not be negative, got `{token}`.");

        return FormatFloatInitializer(value);
    }

    private static bool TryParseFiniteFloatLiteral(string text, out float value)
    {
        var trimmed = text.Trim();
        if (trimmed.EndsWith("f", StringComparison.OrdinalIgnoreCase))
            trimmed = trimmed[..^1];

        if (!float.TryParse(trimmed, NumberStyles.Float, CultureInfo.InvariantCulture, out value))
            return false;

        return float.IsFinite(value);
    }

    private static string FormatFloatInitializer(float value)
    {
        var literal = value.ToString("R", CultureInfo.InvariantCulture);
        if (literal.IndexOf('.') < 0 &&
            literal.IndexOf('e') < 0 &&
            literal.IndexOf('E') < 0)
        {
            literal += ".0";
        }
        return literal + "f";
    }

    private static string BuildGeneratedFileId(string headerPath)
        => $"NLS_FID_{SanitizeIdentifier(headerPath.Replace('\\', '_').Replace('/', '_').Replace('.', '_'))}";

    private static string BuildGeneratedBodyMacroName(string fileId, int line)
        => $"{fileId}_{line}_GENERATED_BODY";

    private static List<int> FindGeneratedBodyLines(string sourceFilePath)
    {
        if (string.IsNullOrWhiteSpace(sourceFilePath) || !File.Exists(sourceFilePath))
            return [];

        var text = File.ReadAllText(sourceFilePath);
        return FindGeneratedBodyLineMatches(text)
            .Select(match => 1 + text.Take(match.Index).Count(ch => ch == '\n'))
            .ToList();
    }

    private static int? FindGeneratedBodyLineForType(string sourceFilePath, string className, int startOffset, int endOffset)
    {
        if (string.IsNullOrWhiteSpace(sourceFilePath) || !File.Exists(sourceFilePath))
            return null;

        var text = File.ReadAllText(sourceFilePath);
        return FindGeneratedBodyLineInClassText(text, className)
               ?? FindGeneratedBodyLineInSpan(text, startOffset, endOffset);
    }

    private static int? FindGeneratedBodyLineInClassText(string text, string className)
    {
        if (string.IsNullOrWhiteSpace(text) || string.IsNullOrWhiteSpace(className))
            return null;

        var classPattern = $@"\b(?:CLASS|STRUCT)\s*\([^)]*\b{Regex.Escape(className)}\b[^)]*\)";
        foreach (Match classMatch in Regex.Matches(text, classPattern, RegexOptions.CultureInvariant))
        {
            var openBraceIndex = text.IndexOf('{', classMatch.Index + classMatch.Length);
            if (openBraceIndex < 0)
                continue;

            var closeBraceIndex = FindMatchingBrace(text, openBraceIndex);
            if (!closeBraceIndex.HasValue)
                continue;

            var bodyLine = FindGeneratedBodyLineMatches(text)
                .Where(match => match.Index > openBraceIndex && match.Index < closeBraceIndex.Value)
                .Select(match => (int?)(1 + text.Take(match.Index).Count(ch => ch == '\n')))
                .FirstOrDefault();
            if (bodyLine.HasValue)
                return bodyLine;
        }

        return null;
    }

    private static int? FindGeneratedBodyLineInSpan(string text, int startOffset, int endOffset)
    {
        if (string.IsNullOrWhiteSpace(text) || startOffset < 0 || endOffset <= startOffset || startOffset >= text.Length)
            return null;

        var clampedEnd = Math.Min(endOffset, text.Length);
        return FindGeneratedBodyLineMatches(text)
            .Where(match => match.Index >= startOffset && match.Index < clampedEnd)
            .Select(match => (int?)(1 + text.Take(match.Index).Count(ch => ch == '\n')))
            .FirstOrDefault();
    }

    private static IEnumerable<Match> FindGeneratedBodyLineMatches(string text)
        => Regex.Matches(text, @"\bGENERATED_BODY\s*\(", RegexOptions.CultureInvariant)
            .Cast<Match>();

    private static int? FindMatchingBrace(string text, int openBraceIndex)
    {
        var depth = 0;
        var inString = false;
        var inLineComment = false;
        var inBlockComment = false;
        char stringDelimiter = '\0';

        for (var index = openBraceIndex; index < text.Length; ++index)
        {
            var ch = text[index];
            var next = index + 1 < text.Length ? text[index + 1] : '\0';

            if (inLineComment)
            {
                if (ch == '\n')
                    inLineComment = false;
                continue;
            }

            if (inBlockComment)
            {
                if (ch == '*' && next == '/')
                {
                    inBlockComment = false;
                    ++index;
                }
                continue;
            }

            if (inString)
            {
                if (ch == '\\')
                {
                    ++index;
                    continue;
                }
                if (ch == stringDelimiter)
                    inString = false;
                continue;
            }

            if (ch == '/' && next == '/')
            {
                inLineComment = true;
                ++index;
                continue;
            }

            if (ch == '/' && next == '*')
            {
                inBlockComment = true;
                ++index;
                continue;
            }

            if (ch == '"' || ch == '\'')
            {
                inString = true;
                stringDelimiter = ch;
                continue;
            }

            if (ch == '{')
            {
                ++depth;
                continue;
            }

            if (ch != '}')
                continue;

            --depth;
            if (depth == 0)
                return index;
        }

        return null;
    }

    private static string BuildPrivateAccessStructName(string qualifiedName)
        => $"PrivateAccess_{SanitizeIdentifier(qualifiedName)}";

    private static string BuildPrivateFieldAccessorName(string fieldName, int index)
        => $"Field_{SanitizeIdentifier(fieldName)}_{index}";

    private static string BuildPrivateMethodAccessorName(string methodName, int index)
        => $"Method_{SanitizeIdentifier(methodName)}_{index}";

    private static string BuildRegisterFunctionName(string qualifiedName)
        => $"RegisterType_{SanitizeIdentifier(qualifiedName)}";

    private static string BuildRegistrarClassName(string qualifiedName)
        => $"StaticTypeRegister_{SanitizeIdentifier(qualifiedName)}";

    private static List<string> GetReflectionAttributes(ICppAttributeContainer container, params string[] markers)
        => GetReflectionAttributeElements(container, markers)
            .Select(static item => item.Text)
            .ToList();

    // Macro annotations are attached to CppAttribute entries. CppAst also
    // exposes a lossy MetaAttribute projection whose values can be a parser
    // list object; using that projection for PROPERTY names creates phantom
    // duplicate bindings.
    private static List<string> GetMacroReflectionAttributes(ICppAttributeContainer container, string marker)
        => GetReflectionAttributeElements(container, marker)
            .Where(static item => item.Element is CppAttribute)
            .Select(static item => item.Text)
            .Distinct(StringComparer.Ordinal)
            .ToList();

    private static List<(string Text, CppElement Element)> GetReflectionAttributeElements(ICppAttributeContainer container, params string[] markers)
        => EnumerateAttributeTexts(container)
            .Where(attribute => markers.Length == 0 || markers.Any(marker => AttributeHasMarker(attribute.Text, marker)))
            .ToList();

    private static IEnumerable<(string Text, CppElement Element)> EnumerateAttributeTexts(ICppAttributeContainer? container)
    {
        if (container is null)
            yield break;

        foreach (var attribute in container.Attributes)
            if (TryGetAnnotateAttributeText(attribute, out var text))
                yield return (text, attribute);

#pragma warning disable CS0618
        foreach (var attribute in container.TokenAttributes)
            if (TryGetAnnotateAttributeText(attribute, out var text))
                yield return (text, attribute);
#pragma warning restore CS0618

        foreach (var attribute in container.MetaAttributes.MetaList)
        {
            if (!string.IsNullOrWhiteSpace(attribute.FeatureName))
                yield return (attribute.FeatureName, (CppElement)container);

            foreach (var (key, value) in attribute.ArgumentMap)
            {
                var valueText = Convert.ToString(value);
                if (!string.IsNullOrWhiteSpace(valueText))
                    yield return ($"{key} = {valueText}", (CppElement)container);
            }
        }
    }

    private static bool TryGetAnnotateAttributeText(CppAttribute attribute, out string text)
    {
        text = string.Empty;
        if (!(attribute.Kind == AttributeKind.AnnotateAttribute
              || string.Equals(attribute.Name, "annotate", StringComparison.OrdinalIgnoreCase)
              || attribute.Name.Contains("annotate", StringComparison.OrdinalIgnoreCase)))
        {
            return false;
        }

        text = !string.IsNullOrWhiteSpace(attribute.Arguments)
            ? attribute.Arguments
            : attribute.ToString();
        return !string.IsNullOrWhiteSpace(text);
    }

    private static bool AttributeHasMarker(string attributeText, string marker)
    {
        if (string.IsNullOrWhiteSpace(attributeText) || string.IsNullOrWhiteSpace(marker))
            return false;

        var trimmed = attributeText.Trim();
        return string.Equals(trimmed, marker, StringComparison.OrdinalIgnoreCase)
               || trimmed.StartsWith($"{marker},", StringComparison.OrdinalIgnoreCase)
               || trimmed.StartsWith($"{marker} ", StringComparison.OrdinalIgnoreCase)
               || trimmed.Contains($", {marker}", StringComparison.OrdinalIgnoreCase);
    }

    private static bool IsReflectionAttribute(CppAttribute attribute)
    {
        if (!(attribute.Kind == AttributeKind.AnnotateAttribute
              || string.Equals(attribute.Name, "annotate", StringComparison.OrdinalIgnoreCase)
              || attribute.Name.Contains("annotate", StringComparison.OrdinalIgnoreCase)))
        {
            return false;
        }

        return string.IsNullOrWhiteSpace(attribute.Arguments)
               || ContainsReflectionMarker(attribute.Arguments)
               || ContainsReflectionMarker(attribute.ToString());
    }

    private static bool IsReflectionMetaAttribute(MetaAttribute attribute)
    {
        if (attribute is null)
            return false;

        if (ContainsReflectionMarker(attribute.FeatureName))
            return true;

        return attribute.ArgumentMap.Keys.Any(ContainsReflectionMarker)
               || attribute.ArgumentMap.Values.Any(value => ContainsReflectionMarker(Convert.ToString(value)));
    }

    private static bool ContainsReflectionMarker(string? text)
        => !string.IsNullOrWhiteSpace(text)
           && text.IndexOf("Reflection", StringComparison.OrdinalIgnoreCase) >= 0;

    private static bool ContainsAnyMarker(string? text, params string[] markers)
        => !string.IsNullOrWhiteSpace(text)
           && markers.Any(marker => text.IndexOf(marker, StringComparison.OrdinalIgnoreCase) >= 0);

    private static Dictionary<string, string> ParseAttributeNamedArguments(string attributeText, string marker)
    {
        var result = new Dictionary<string, string>(StringComparer.Ordinal);
        var body = StripAttributeMarker(attributeText, marker);
        foreach (var entry in SplitTopLevel(body, ','))
        {
            var trimmed = entry.Trim();
            var separatorIndex = trimmed.IndexOf('=', StringComparison.Ordinal);
            if (separatorIndex <= 0)
                continue;

            var key = trimmed[..separatorIndex].Trim();
            var value = trimmed[(separatorIndex + 1)..].Trim();
            if (string.IsNullOrWhiteSpace(key) || string.IsNullOrWhiteSpace(value))
                continue;

            result[key] = value;
        }

        return result;
    }

    private static bool HasNamedAttributeArgument(string attributeText, string key)
        => ParseAttributeNamedArguments(attributeText, ExtractAttributeMarker(attributeText)).ContainsKey(key);

    private static string StripAttributeMarker(string attributeText, string marker)
    {
        var trimmed = attributeText.Trim();
        if (trimmed.StartsWith(marker, StringComparison.OrdinalIgnoreCase))
            trimmed = trimmed[marker.Length..].TrimStart();
        if (trimmed.StartsWith(",", StringComparison.Ordinal))
            trimmed = trimmed[1..].TrimStart();
        // CppAst's MetaAttribute view represents annotate payloads as
        // "Marker = value", while its attribute view uses "Marker, value".
        // Both are one logical macro argument.
        if (trimmed.StartsWith("=", StringComparison.Ordinal))
            trimmed = trimmed[1..].TrimStart();
        return trimmed;
    }

    private static string ExtractAttributeMarker(string attributeText)
    {
        var trimmed = attributeText.Trim();
        var separatorIndex = trimmed.IndexOfAny(new[] { ',', ' ', '\t' });
        return separatorIndex < 0 ? trimmed : trimmed[..separatorIndex];
    }


    private static string ExtractNamespace(string fullName, string className)
    {
        if (string.IsNullOrWhiteSpace(fullName))
            return string.Empty;

        var suffix = $"::{className}";
        return fullName.EndsWith(suffix, StringComparison.Ordinal)
            ? fullName[..^suffix.Length]
            : string.Empty;
    }

    private static string ToGeneratedIncludePath(string rootDir, string headerPath)
    {
        var runtimeDir = Path.Combine(rootDir, "Runtime");
        var rel = Path.GetRelativePath(runtimeDir, headerPath).Replace('\\', '/');
        var slash = rel.IndexOf('/');
        return slash >= 0 ? rel[(slash + 1)..] : rel;
    }

    private static string NormalizeTypeName(string typeName)
        => string.IsNullOrWhiteSpace(typeName) ? string.Empty : typeName.Replace("class ", string.Empty).Replace("struct ", string.Empty).Trim();

    private static string NormalizeAstMemberTypeName(
        CppType? type,
        CppClass owner,
        IReadOnlyDictionary<string, List<string>> visibleTypes)
        => NormalizeAstMemberTypeName(GetAstTypeName(type), owner, visibleTypes);

    private static string NormalizeAstMemberTypeName(
        string typeName,
        CppClass owner,
        IReadOnlyDictionary<string, List<string>> visibleTypes)
    {
        var normalized = NormalizeTypeName(typeName);
        if (string.IsNullOrWhiteSpace(normalized))
            return string.Empty;

        normalized = NormalizeStdTypeName(normalized);
        normalized = NormalizeFixedWidthIntegerTypeName(normalized);
        normalized = NormalizeTrailingConstReference(normalized);
        normalized = QualifyTypeName(normalized, ExtractNamespace(owner.FullName, owner.Name), visibleTypes);

        foreach (var nestedEnum in owner.Enums)
        {
            if (string.Equals(normalized, nestedEnum.Name, StringComparison.Ordinal))
                return $"{owner.FullName}::{nestedEnum.Name}";
        }

        return normalized;
    }

    private static string GetAstTypeName(CppType? type)
    {
        switch (type)
        {
        case null:
            return string.Empty;
        case CppQualifiedType qualified:
            return GetAstTypeName(qualified.ElementType);
        case CppReferenceType reference:
            return $"{GetAstTypeName(reference.ElementType)}&";
        case CppPointerType pointer:
            return $"{GetAstTypeName(pointer.ElementType)}*";
        case CppTypedef typedef:
            // A C++ alias shares the underlying type's reflection identity.
            // Keep standard-library aliases such as std::string intact, since
            // their implementation types are not the public serialized type.
            var aliasName = !string.IsNullOrWhiteSpace(typedef.FullName) ? typedef.FullName : typedef.Name;
            return aliasName.StartsWith("std::", StringComparison.Ordinal)
                ? aliasName : GetAstTypeName(typedef.ElementType);
        case CppClass cls:
            return !string.IsNullOrWhiteSpace(cls.FullName) ? cls.FullName : cls.Name;
        case CppEnum cppEnum:
            return !string.IsNullOrWhiteSpace(cppEnum.FullName) ? cppEnum.FullName : cppEnum.Name;
        case CppUnexposedType unexposed:
            return NormalizeUnexposedAstTypeName(unexposed);
        default:
            return type.GetDisplayName();
        }
    }

    private static string NormalizeUnexposedAstTypeName(CppUnexposedType type)
    {
        var name = NormalizeStdTypeName(type.Name);
        if (type.TemplateParameters.Count == 0)
            return name;

        var openGenericIndex = name.IndexOf('<');
        var genericName = openGenericIndex >= 0 ? name[..openGenericIndex].Trim() : name;
        return $"{genericName}<{string.Join(", ", type.TemplateParameters.Select(GetAstTypeName))}>";
    }

    private static string NormalizeStdTypeName(string typeName)
    {
        var normalized = Regex.Replace(typeName, @"(?<![\w:])basic_string(?![\w:])", "std::string", RegexOptions.CultureInvariant);
        normalized = Regex.Replace(
            normalized,
            @"std::basic_string\s*<\s*char\s*,\s*std::char_traits\s*<\s*char\s*>\s*,\s*std::allocator\s*<\s*char\s*>\s*>",
            "std::string",
            RegexOptions.CultureInvariant);
        normalized = Regex.Replace(normalized, @"(?<![\w:])string(?![\w:])", "std::string", RegexOptions.CultureInvariant);
        normalized = Regex.Replace(normalized, @"(?<![\w:])vector\s*<", "std::vector<", RegexOptions.CultureInvariant);
        normalized = Regex.Replace(normalized, @"(?<![\w:])Array\s*<", "NLS::Array<", RegexOptions.CultureInvariant);
        normalized = Regex.Replace(normalized, @",\s*std::allocator\s*<\s*([^<>]+?)\s*>\s*(?=>)", string.Empty, RegexOptions.CultureInvariant);
        return normalized;
    }

    private static string NormalizeTrailingConstReference(string typeName)
    {
        var normalized = typeName.Trim();
        normalized = Regex.Replace(normalized, @"\s+const\s*([&*])", "$1", RegexOptions.CultureInvariant);
        normalized = Regex.Replace(normalized, @"([&*])\s+const\b", "$1", RegexOptions.CultureInvariant);
        normalized = Regex.Replace(normalized, @"\s+", " ", RegexOptions.CultureInvariant).Trim();
        return normalized;
    }

    private static bool IsBindableMethodName(string methodName)
        => !string.IsNullOrWhiteSpace(methodName)
           && Regex.IsMatch(methodName, @"^[A-Za-z_]\w*$", RegexOptions.CultureInvariant)
           && !UnsupportedMethodNames.Contains(methodName);

    private static string SanitizeIdentifier(string value)
        => Regex.Replace(value, @"[^A-Za-z0-9_]", "_", RegexOptions.CultureInvariant);

    private static StringComparison PathComparison => OperatingSystem.IsWindows()
        ? StringComparison.OrdinalIgnoreCase
        : StringComparison.Ordinal;
}
