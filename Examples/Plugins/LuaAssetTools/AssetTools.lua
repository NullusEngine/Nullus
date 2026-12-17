return {
    startup = function(host)
        assert(host.register_extension("org.nullus.sample.luatools.localization", "asset.importer",
            function(event, delta, value, payload)
                local request = assert(host.json_decode(payload))
                if event == 10 then
                    return assert(host.json_encode({ extensions = { ".lualoc" }, assetType = "localization", version = 1 }))
                end
                if request.operation == "dependencies" then
                    return assert(host.json_encode({ files = host.json_array(), assets = host.json_array() }))
                end
                local entries = {}
                for line in assert(host.read_source()):gmatch("[^\r\n]+") do
                    if line:sub(1, 1) ~= "#" then
                        local key, text = line:match("^([^=]+)=(.*)$")
                        assert(key, "localization lines must be key=value")
                        assert(entries[key] == nil, "duplicate localization key")
                        entries[key] = text
                    end
                end
                local text = assert(host.json_encode({ version = 1, locale = request.settings.LOCALE or "en", entries = entries }))
                return assert(host.json_encode({ primarySubAssetKey = "table", artifacts = {
                    { subAssetKey = "table", artifactType = "localization", loaderId = "localization", text = text }
                }}))
            end))
    end
}
