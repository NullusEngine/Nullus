using System.Globalization;
using System.Reflection;
using System.Text;
using System.Text.Json;
using System.Text.Json.Serialization;
using System.Runtime.InteropServices;

namespace Nullus.ECS;

[AttributeUsage(AttributeTargets.Class | AttributeTargets.Struct, Inherited = false)]
public sealed class EcsComponentAttribute(string name, uint version = 1) : Attribute
{
    public string Name { get; } = name;
    public uint Version { get; } = version;
    public bool Enableable { get; set; }
    public bool Tag { get; set; }
}

[JsonConverter(typeof(EntityConverter))]
public readonly record struct Entity(ulong World, uint Index, uint Generation)
{
    public bool IsValid => World != 0 && Index != uint.MaxValue && Generation != 0;
    public bool IsAlive => IsValid && new World(World).IsAlive(this);
    public string Id => IsValid ? $"{World}:{Index}:{Generation}" : "";
    public override string ToString() => Id;
    public static Entity Parse(string id)
    {
        if (id.Length == 0) return default;
        string[] values = id.Split(':');
        if (values.Length != 3 ||
            !ulong.TryParse(values[0], NumberStyles.None, CultureInfo.InvariantCulture, out ulong world) ||
            !uint.TryParse(values[1], NumberStyles.None, CultureInfo.InvariantCulture, out uint index) ||
            !uint.TryParse(values[2], NumberStyles.None, CultureInfo.InvariantCulture, out uint generation))
            throw new FormatException("Invalid ECS Entity identifier.");
        Entity result = new(world, index, generation);
        if (!result.IsValid) throw new FormatException("Invalid ECS Entity fields.");
        return result;
    }
}

public sealed class EcsException(int code, string message) : InvalidOperationException(message)
{
    public int Code { get; } = code;
}

public sealed class QueryFilter
{
    public string[] all = [], any = [], none = [], enabled = [], disabled = [];
    public bool includeDisabled;
    public uint offset;
    public uint limit = 4096;
    public ChangedFilter[] changed = [];
}
public readonly record struct ChangedFilter(string type, string version);
public readonly record struct QueryResult(Entity[] Entities, ulong Total);
public readonly record struct ComponentType(string name, string id, uint version, uint kind, bool readable, bool writable);

public readonly record struct World(ulong Id)
{
    public static World? Default
    {
        get
        {
            ulong id = ulong.Parse(EcsNative.Call(0, new { }).GetProperty("world").GetString()!, CultureInfo.InvariantCulture);
            return id == 0 ? null : new World(id);
        }
    }
    private Dictionary<string, object?> Request(Entity? entity = null, string? type = null)
    {
        if (Id == 0) throw new InvalidOperationException("ECS World is not bound.");
        Dictionary<string, object?> request = new() { ["world"] = Id.ToString(CultureInfo.InvariantCulture) };
        if (entity is { } value) request["entity"] = value.Id;
        if (type is not null) request["type"] = type;
        return request;
    }
    public Entity Create() => Entity.Parse(EcsNative.Call(2, Request()).GetProperty("entity").GetString()!);
    public void Destroy(Entity entity) => EcsNative.Call(3, Request(entity));
    public bool IsAlive(Entity entity) => EcsNative.Call(1, Request(entity)).GetProperty("alive").GetBoolean();
    public ComponentType[] Types() => EcsNative.Call(4, Request()).GetProperty("types").Deserialize<ComponentType[]>(EcsNative.Json)!;
    public ulong ChangeToken => ulong.Parse(EcsNative.Call(15, Request()).GetProperty("version").GetString()!, CultureInfo.InvariantCulture);
    public void Register<T>(T defaults)
    {
        EcsComponentAttribute schema = Definition<T>();
        Dictionary<string, object?> request = Request();
        request["name"] = schema.Name; request["version"] = schema.Version;
        request["kind"] = schema.Tag ? "Tag" : schema.Enableable ? "Enableable" : "Data";
        request["default"] = defaults;
        EcsNative.Call(5, request);
    }
    public bool Has<T>(Entity entity) => Has(entity, Definition<T>().Name);
    public bool Has(Entity entity, string type) => EcsNative.Call(6, Request(entity, type)).GetProperty("has").GetBoolean();
    public T Get<T>(Entity entity) => Get(entity, Definition<T>().Name).Deserialize<T>(EcsNative.Json)!;
    public JsonElement Get(Entity entity, string type) => EcsNative.Call(7, Request(entity, type)).GetProperty("data").Clone();
    public void Add<T>(Entity entity, T value) => Add(entity, Definition<T>().Name, value);
    public void Add(Entity entity, string type, object? value)
    { Dictionary<string, object?> request = Request(entity, type); request["data"] = value; EcsNative.Call(8, request); }
    public void AddDefault<T>(Entity entity) => EcsNative.Call(8, Request(entity, Definition<T>().Name));
    public void Set<T>(Entity entity, T value) => Set(entity, Definition<T>().Name, value);
    public void Set(Entity entity, string type, object? value)
    { Dictionary<string, object?> request = Request(entity, type); request["data"] = value; EcsNative.Call(9, request); }
    public bool Remove<T>(Entity entity) => Remove(entity, Definition<T>().Name);
    public bool Remove(Entity entity, string type) => EcsNative.Call(10, Request(entity, type)).GetProperty("removed").GetBoolean();
    public void Enable<T>(Entity entity, bool enabled) => Enable(entity, Definition<T>().Name, enabled);
    public void Enable(Entity entity, string type, bool enabled)
    { Dictionary<string, object?> request = Request(entity, type); request["enabled"] = enabled; EcsNative.Call(11, request); }
    public bool IsEnabled<T>(Entity entity) => EcsNative.Call(12, Request(entity, Definition<T>().Name)).GetProperty("enabled").GetBoolean();
    public QueryResult Query(QueryFilter? filter = null)
    {
        Dictionary<string, object?> request = QueryRequest(filter ?? new());
        JsonElement result = EcsNative.Call(13, request);
        Entity[] entities = result.GetProperty("entities").Deserialize<Entity[]>(EcsNative.Json)!;
        return new(entities, ulong.Parse(result.GetProperty("count").GetString()!, CultureInfo.InvariantCulture));
    }
    public QueryResult Query<T>() => Query(new() { all = [Definition<T>().Name] });
    public ulong Count(QueryFilter? filter = null) => ulong.Parse(
        EcsNative.Call(14, QueryRequest(filter ?? new())).GetProperty("count").GetString()!, CultureInfo.InvariantCulture);
    private Dictionary<string, object?> QueryRequest(QueryFilter filter)
    {
        Dictionary<string, object?> request = Request();
        request["all"] = filter.all; request["any"] = filter.any; request["none"] = filter.none;
        request["enabled"] = filter.enabled; request["disabled"] = filter.disabled; request["includeDisabled"] = filter.includeDisabled;
        request["limit"] = filter.limit; request["offset"] = filter.offset; request["changed"] = filter.changed;
        return request;
    }
    private static EcsComponentAttribute Definition<T>() => typeof(T).GetCustomAttribute<EcsComponentAttribute>()
        ?? throw new InvalidOperationException($"{typeof(T).FullName} needs an EcsComponent attribute with a stable native schema name.");
}

// Built-in data uses the native field codec. No managed layout is blitted.
[EcsComponent("Nullus.ECS.LocalTransform")]
public struct LocalTransform
{
    public float[] position = [0, 0, 0];
    public float[] rotation = [0, 0, 0, 1];
    public float[] scale = [1, 1, 1];
    public LocalTransform() { }
}
[EcsComponent("Nullus.ECS.WorldTransform")]
public struct WorldTransform
{
    public float[] matrix;
    public ulong revision;
}
[EcsComponent("Nullus.ECS.Parent")]
[JsonConverter(typeof(ParentConverter))]
public struct Parent { public Entity entity; }
public sealed class ParentConverter : JsonConverter<Parent>
{
    public override Parent Read(ref Utf8JsonReader reader, Type type, JsonSerializerOptions options)
    { using JsonDocument document = JsonDocument.ParseValue(ref reader); return new() { entity = Entity.Parse(document.RootElement.GetProperty("entity").GetString()!) }; }
    public override void Write(Utf8JsonWriter writer, Parent value, JsonSerializerOptions options)
    { writer.WriteStartObject(); writer.WriteString("entity", value.entity.Id); writer.WriteEndObject(); }
}

public sealed class EntityConverter : JsonConverter<Entity>
{
    public override Entity Read(ref Utf8JsonReader reader, Type typeToConvert, JsonSerializerOptions options)
    {
        if (reader.TokenType == JsonTokenType.String) return Entity.Parse(reader.GetString()!);
        using JsonDocument document = JsonDocument.ParseValue(ref reader);
        return Entity.Parse(document.RootElement.GetProperty("$entity").GetString()!);
    }
    public override void Write(Utf8JsonWriter writer, Entity value, JsonSerializerOptions options)
    { writer.WriteStartObject(); writer.WriteString("$entity", value.Id); writer.WriteEndObject(); }
}

internal static unsafe class EcsNative
{
    private static delegate* unmanaged<uint, byte*, uint, byte**, uint*, int> _invoke;
    internal static readonly JsonSerializerOptions Json = MakeOptions();
    private static JsonSerializerOptions MakeOptions()
    {
        JsonSerializerOptions options = new() { IncludeFields = true, MaxDepth = 32 };
        options.Converters.Add(new FloatConverter()); options.Converters.Add(new DoubleConverter());
        return options;
    }
    internal static void Install(global::Nullus.NativeApiTable table) =>
        _invoke = table.Header.Size >= 352 + (uint)IntPtr.Size ? table.InvokeEcs : null;
    internal static JsonElement Call(uint operation, object request)
    {
        if (_invoke == null) throw new NotSupportedException("This native host does not expose the ECS value API.");
        byte[] input = JsonSerializer.SerializeToUtf8Bytes(request, Json);
        if (input.Length > 1024 * 1024) throw new ArgumentException("ECS request exceeds the byte limit.");
        fixed (byte* data = input)
        {
            byte* output = null; uint length = 0;
            int code = _invoke(operation, data, checked((uint)input.Length), &output, &length);
            string response = output == null ? "{}" : Marshal.PtrToStringUTF8((nint)output, checked((int)length)) ?? "{}";
            using JsonDocument document = JsonDocument.Parse(response);
            if (code != 0) throw new EcsException(code, document.RootElement.TryGetProperty("error", out var error) ? error.GetString()! : "ECS operation failed.");
            return document.RootElement.Clone();
        }
    }
    private sealed class FloatConverter : JsonConverter<float>
    {
        public override float Read(ref Utf8JsonReader reader, Type type, JsonSerializerOptions options) => reader.GetSingle();
        public override void Write(Utf8JsonWriter writer, float value, JsonSerializerOptions options)
        {
            if (!float.IsFinite(value)) throw new ArgumentException("ECS numbers must be finite.");
            string text = value.ToString("R", CultureInfo.InvariantCulture);
            writer.WriteRawValue(text.IndexOfAny(['.', 'E', 'e']) < 0 ? text + ".0" : text);
        }
    }
    private sealed class DoubleConverter : JsonConverter<double>
    {
        public override double Read(ref Utf8JsonReader reader, Type type, JsonSerializerOptions options) => reader.GetDouble();
        public override void Write(Utf8JsonWriter writer, double value, JsonSerializerOptions options)
        {
            if (!double.IsFinite(value)) throw new ArgumentException("ECS numbers must be finite.");
            string text = value.ToString("R", CultureInfo.InvariantCulture);
            writer.WriteRawValue(text.IndexOfAny(['.', 'E', 'e']) < 0 ? text + ".0" : text);
        }
    }
}
