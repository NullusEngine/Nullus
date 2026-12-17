public sealed record GeneratedFieldTemplateModel(
    string Name,
    string TypeName,
    string FieldTypeResolverExpression,
    string GetterExpression,
    string SetterExpression,
    bool IsPrivate,
    string AccessorName,
    List<GeneratedTypeMetaTemplateModel> FieldMetas);

public sealed record GeneratedMethodTemplateModel(
    string Name,
    string PointerExpression,
    bool IsStatic,
    bool IsPrivate,
    string AccessorName,
    List<GeneratedTypeMetaTemplateModel> MethodMetas);

public sealed record GeneratedTypeMetaTemplateModel(
    string PropertyTypeName,
    string InitializerArguments);

public sealed record GeneratedPrivateFieldTemplateModel(
    string Name,
    string AccessorName);

public sealed record GeneratedPrivateMethodTemplateModel(
    string Name,
    string AccessorName,
    string PointerExpression);

public sealed record GeneratedTypeTemplateModel(
    string ClassName,
    string QualifiedName,
    bool EnableObjectBridge,
    string AccessStructName,
    string RegisterFunctionName,
    string RegistrarClassName,
    string GeneratedBodyMacroName,
    bool HasGeneratedBody,
    bool IsEnum,
    List<string> EnumValues,
    List<string> Bases,
    List<string> ObjectRefFieldTypeRegistrations,
    List<GeneratedTypeMetaTemplateModel> TypeMetas,
    List<GeneratedFieldTemplateModel> Fields,
    List<GeneratedMethodTemplateModel> Methods);

public sealed record GeneratedPrivateTypeTemplateModel(
    string ClassName,
    string QualifiedName,
    bool EnableObjectBridge,
    string AccessStructName,
    string RegisterFunctionName,
    string RegistrarClassName,
    string GeneratedBodyMacroName,
    List<GeneratedPrivateFieldTemplateModel> PrivateFields,
    List<GeneratedPrivateMethodTemplateModel> PrivateMethods);

public sealed record HeaderTemplateModel(
    string HeaderPath,
    string FileId,
    string HeaderIncludePath,
    string GeneratedHeaderIncludePath,
    bool RequiresGeneratedHeaderIncludeInSource,
    List<GeneratedTypeTemplateModel> Types,
    List<GeneratedPrivateTypeTemplateModel> PrivateTypes);

public sealed record ModuleTemplateModel(
    string SanitizedTargetName,
    string LinkFunctionName,
    List<string> GeneratedSourceIncludes,
    string EditorExtensionSourceInclude);

public sealed record ModuleHeaderTemplateModel(
    string LinkFunctionName,
    string EditorExtensionRegistrationFunctionName);

public sealed record GeneratedEditorExtensionDescriptorTemplateModel(
    string HeaderIncludePath,
    string TargetTypeName,
    string EditorTypeName,
    string Identifier,
    bool EditorForChildClasses,
    bool IsFallback,
    bool SupportsMultiObject,
    int Priority,
    string FactoryFunctionName);

public sealed record EditorExtensionTemplateModel(
    string RegistrationFunctionName,
    List<GeneratedEditorExtensionDescriptorTemplateModel> Descriptors);
