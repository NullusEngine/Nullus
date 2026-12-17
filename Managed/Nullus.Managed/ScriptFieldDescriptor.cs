namespace Nullus;

[AttributeUsage(AttributeTargets.Field, AllowMultiple = false, Inherited = true)]
public sealed class SerializeFieldAttribute : Attribute;

[AttributeUsage(AttributeTargets.Field, AllowMultiple = false, Inherited = true)]
public sealed class SerializeReferenceAttribute : Attribute;

[AttributeUsage(AttributeTargets.Field, AllowMultiple = true, Inherited = true)]
public sealed class FormerlySerializedAsAttribute(string oldName) : Attribute
{
    public string OldName { get; } = oldName;
}

// Field attributes are declarative metadata only. The native Inspector maps
// them to its shared drawer contract; managed code never supplies UI callbacks.
[AttributeUsage(AttributeTargets.Field, AllowMultiple = false, Inherited = true)]
public sealed class DisplayNameAttribute(string value) : Attribute
{
    public string Value { get; } = value;
}

[AttributeUsage(AttributeTargets.Field, AllowMultiple = false, Inherited = true)]
public sealed class TooltipAttribute(string value) : Attribute
{
    public string Value { get; } = value;
}

[AttributeUsage(AttributeTargets.Field, AllowMultiple = false, Inherited = true)]
public sealed class HeaderAttribute(string value) : Attribute
{
    public string Value { get; } = value;
}

[AttributeUsage(AttributeTargets.Field, AllowMultiple = false, Inherited = true)]
public sealed class SpaceAttribute(float value) : Attribute
{
    public float Value { get; } = value;
}

[AttributeUsage(AttributeTargets.Field, AllowMultiple = false, Inherited = true)]
public sealed class RangeAttribute(float minimum, float maximum) : Attribute
{
    public float Minimum { get; } = minimum;
    public float Maximum { get; } = maximum;
}

[AttributeUsage(AttributeTargets.Field, AllowMultiple = false, Inherited = true)]
public sealed class MinAttribute(float value) : Attribute
{
    public float Value { get; } = value;
}

[AttributeUsage(AttributeTargets.Field, AllowMultiple = false, Inherited = true)]
public sealed class MaxAttribute(float value) : Attribute
{
    public float Value { get; } = value;
}

[AttributeUsage(AttributeTargets.Field, AllowMultiple = false, Inherited = true)]
public sealed class MultilineAttribute : Attribute;

[AttributeUsage(AttributeTargets.Field, AllowMultiple = false, Inherited = true)]
public sealed class DelayedAttribute : Attribute;

[AttributeUsage(AttributeTargets.Field, AllowMultiple = false, Inherited = true)]
public sealed class ReadOnlyAttribute : Attribute;

[AttributeUsage(AttributeTargets.Field, AllowMultiple = false, Inherited = true)]
public sealed class HideInInspectorAttribute : Attribute;

[AttributeUsage(AttributeTargets.Field, AllowMultiple = false, Inherited = true)]
public sealed class FlagsAttribute : Attribute;

[AttributeUsage(AttributeTargets.Field, AllowMultiple = false, Inherited = true)]
public sealed class NonReorderableAttribute : Attribute;

[AttributeUsage(AttributeTargets.Field, AllowMultiple = false, Inherited = true)]
public sealed class EnumButtonsAttribute(bool includeObsolete = false) : Attribute
{
    public bool IncludeObsolete { get; } = includeObsolete;
}

[AttributeUsage(AttributeTargets.Field, AllowMultiple = false, Inherited = true)]
public sealed class ColorUsageAttribute : Attribute
{
    public readonly bool showAlpha = true;
    public readonly bool hdr = false;

    [Obsolete("This field is no longer used for anything.")]
    public readonly float minBrightness = 0.0f;
    [Obsolete("This field is no longer used for anything.")]
    public readonly float maxBrightness = 8.0f;
    [Obsolete("This field is no longer used for anything.")]
    public readonly float minExposureValue = 1.0f / 8.0f;
    [Obsolete("This field is no longer used for anything.")]
    public readonly float maxExposureValue = 3.0f;

    public ColorUsageAttribute() : this(true, false) { }
    public ColorUsageAttribute(bool showAlpha) : this(showAlpha, false) { }
    public ColorUsageAttribute(bool showAlpha, bool hdr)
    {
        this.showAlpha = showAlpha;
        this.hdr = hdr;
    }

    [Obsolete("Brightness and exposure parameters are no longer used for anything. Use ColorUsageAttribute(bool showAlpha, bool hdr)")]
    public ColorUsageAttribute(bool showAlpha, bool hdr, float minBrightness, float maxBrightness,
        float minExposureValue, float maxExposureValue)
        : this(showAlpha, hdr)
    {
        this.minBrightness = minBrightness;
        this.maxBrightness = maxBrightness;
        this.minExposureValue = minExposureValue;
        this.maxExposureValue = maxExposureValue;
    }

    public bool ShowAlpha => showAlpha;
    public bool Hdr => hdr;
}

public enum ColorSpace
{
    Uninitialized = -1,
    Gamma = 0,
    Linear = 1
}

[AttributeUsage(AttributeTargets.Field, AllowMultiple = false, Inherited = true)]
public sealed class GradientUsageAttribute : Attribute
{
    public readonly bool hdr;
    public readonly ColorSpace colorSpace;

    public GradientUsageAttribute(bool hdr) : this(hdr, ColorSpace.Gamma) { }

    public GradientUsageAttribute(bool hdr, ColorSpace colorSpace)
    {
        this.hdr = hdr;
        this.colorSpace = colorSpace;
    }
}

[AttributeUsage(AttributeTargets.Field, AllowMultiple = false, Inherited = true)]
public sealed class ReferenceTypeConstraintAttribute(string typeName) : Attribute
{
    public string TypeName { get; } = typeName;
}

public sealed record ManagedScriptFieldMetadata(
    string DisplayName,
    string Tooltip,
    string Header,
    float? SpaceBefore,
    float? RangeMin,
    float? RangeMax,
    float? Min,
    float? Max,
    bool Multiline,
    bool Delayed,
    bool ReadOnly,
    bool HideInInspector,
    bool Flags,
    bool NonReorderable,
    bool EnumButtons,
    bool EnumIncludeObsolete,
    IReadOnlyList<string> EnumObsoleteNames,
    bool ColorUsage,
    bool ColorShowAlpha,
    bool ColorHdr,
    bool GradientUsage,
    bool GradientHdr,
    int GradientColorSpace,
    string ReferenceTypeConstraint)
{
    public static ManagedScriptFieldMetadata Empty { get; } = new(
        string.Empty,
        string.Empty,
        string.Empty,
        null,
        null,
        null,
        null,
        null,
        false,
        false,
        false,
        false,
        false,
        false,
        false,
        false,
        Array.Empty<string>(),
        false,
        true,
        false,
        false,
        false,
        0,
        string.Empty);
}

public sealed record ManagedScriptFieldDescriptor(
    ulong Id,
    string Name,
    string TypeName,
    IReadOnlyList<string> Aliases,
    ManagedScriptFieldMetadata Metadata,
    string ValueKind = "Struct",
    Type? FieldType = null)
{
    public ManagedScriptFieldDescriptor(
        ulong id,
        string name,
        string typeName,
        IReadOnlyList<string> aliases)
        : this(id, name, typeName, aliases, ManagedScriptFieldMetadata.Empty)
    {
    }
}
