set(model_format Gltf)
set(model_extensions .gltf .glb)
set(model_decoder [=[[](const ModelReadRequest& request) { return GltfParser{}.Read(request); }]=])
