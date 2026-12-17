using System.Text.Json;
using System.Text.Json.Nodes;
using Nullus.Plugins;

namespace Nullus.SamplePlugin;

public sealed class AssetToolsPlugin : IPlugin
{
    public void Startup(PluginContext context)
    {
        context.RegisterRequestExtension("org.nullus.sample.csharptools.localization", "asset.importer", (kind, payload) =>
        {
            using var document = JsonDocument.Parse(payload);
            var request = document.RootElement;
            if (kind == 10)
                return new JsonObject { ["extensions"] = new JsonArray(".csloc"), ["assetType"] = "localization", ["version"] = 1 }.ToJsonString();
            if (request.GetProperty("operation").GetString() == "dependencies")
                return new JsonObject { ["files"] = new JsonArray(), ["assets"] = new JsonArray() }.ToJsonString();
            context.Stopping.ThrowIfCancellationRequested();
            var entries = new Dictionary<string, string>();
            var path = request.GetProperty("sourcePath").GetString()!;
            if (new FileInfo(path).Length > 16 * 1024 * 1024) throw new InvalidOperationException("Localization source exceeds 16 MiB.");
            foreach (var line in File.ReadLines(path))
            {
                if (line.Length == 0 || line.StartsWith('#')) continue;
                var split = line.IndexOf('=');
                if (split <= 0 || !entries.TryAdd(line[..split], line[(split + 1)..]))
                    throw new InvalidOperationException("Localization lines must have unique key=value entries.");
            }
            var locale = request.GetProperty("settings").TryGetProperty("LOCALE", out var value) ? value.GetString()! : "en";
            // JsonNode uses BCL types, avoiding default serializer caches that
            // can retain plugin-defined anonymous types and their collectible ALC.
            var values = new JsonObject(); foreach (var pair in entries) values[pair.Key] = pair.Value;
            var text = new JsonObject { ["version"] = 1, ["locale"] = locale, ["entries"] = values }.ToJsonString();
            return new JsonObject { ["primarySubAssetKey"] = "table", ["artifacts"] = new JsonArray(new JsonObject {
                ["subAssetKey"] = "table", ["artifactType"] = "localization", ["loaderId"] = "localization", ["text"] = text
            }) }.ToJsonString();
        });
    }
    public void RequestStop() { }
    public void Dispose() { }
}
