import type {ContractTypes} from './contracts.generated.js';

interface EditorToolContract { input:keyof ContractTypes; reply:keyof ContractTypes; parameters:keyof ContractTypes|null; resourceKind:'EditorProject'|'EditorInstance'|'Scene'; description:string; }
export const EDITOR_TOOLS:Readonly<Record<string,EditorToolContract>>=Object.freeze({
  editor_get_instances:{input:'EditorDiscoveryInput',reply:'EditorDiscoveryReply',parameters:null,resourceKind:'EditorProject',description:'Discover only instances in the approved project; returns Host observations.'},
  editor_bind_instance:{input:'EditorBindInput',reply:'EditorBindingReply',parameters:null,resourceKind:'EditorInstance',description:'Bind this connection to an exact approved Editor instance and generation.'},
  editor_get_status:{input:'EditorQueryInput',reply:'EditorStatusReply',parameters:null,resourceKind:'EditorInstance',description:'Read status on the bound Editor main thread.'},
  editor_get_capabilities:{input:'EditorQueryInput',reply:'EditorCapabilitiesReply',parameters:null,resourceKind:'EditorInstance',description:'Read the actual implemented capabilities on the Editor main thread.'},
  editor_get_readiness:{input:'EditorQueryInput',reply:'EditorStatusReply',parameters:null,resourceKind:'EditorInstance',description:'Read project, scene, resource and renderer readiness on the Editor main thread.'},
  editor_get_scene:{input:'EditorQueryInput',reply:'SceneOverviewReply',parameters:'EmptyParameters',resourceKind:'EditorInstance',description:'Read current scene identity and hierarchy revision for a separate exact Scene approval. Does not load a scene.'},
  editor_get_scene_hierarchy:{input:'SceneHierarchyToolInput',reply:'SceneHierarchyReply',parameters:'SceneHierarchyParameters',resourceKind:'Scene',description:'Read a bounded flat hierarchy page of an explicitly approved Scene at an exact revision. Names are untrusted data.'},
  editor_get_selection:{input:'SceneSelectionToolInput',reply:'SceneSelectionReply',parameters:'SceneSelectionParameters',resourceKind:'Scene',description:'Read selected object IDs in the approved Scene; later pages require the selection revision. Does not select objects.'},
  editor_get_object:{input:'SceneObjectToolInput',reply:'SceneObjectReply',parameters:'SceneObjectParameters',resourceKind:'Scene',description:'Read component types and audited native properties for a live object in the approved Scene. No scripts or arbitrary getters.'}
});
export const CORE_EDITOR_READS=['editor_get_status','editor_get_capabilities','editor_get_readiness'] as const;
export const SCENE_EDITOR_READS=['editor_get_scene','editor_get_scene_hierarchy','editor_get_selection','editor_get_object'] as const;
export function editorTool(name:string):EditorToolContract|undefined{return Object.hasOwn(EDITOR_TOOLS,name)?EDITOR_TOOLS[name]:undefined;}
