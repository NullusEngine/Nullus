namespace Nullus;

// Uses an id registered with the editor's icon catalog. A derived Behaviour
// can override the icon declared by its base class.
[AttributeUsage(AttributeTargets.Class, AllowMultiple = false, Inherited = true)]
public sealed class IconAttribute(string iconId) : Attribute
{
    public string IconId { get; } = iconId;
}
