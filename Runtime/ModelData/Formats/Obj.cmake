set(model_format Obj)
set(model_extensions .obj)
set(model_decoder [=[[](const ModelReadRequest& request) { return AssimpParser{}.Read(request); }]=])
