/** Real Editor acceptance, separate from native transport fixtures.
 * The runner owns every Editor/project it touches; failure never substitutes
 * mock state for a real Editor observation. No production write tool is added. */
import assert from 'node:assert/strict';
import {spawn,type ChildProcessWithoutNullStreams} from 'node:child_process';
import {createHash,randomUUID} from 'node:crypto';
import {mkdirSync,writeFileSync,readFileSync,realpathSync,existsSync,lstatSync,unlinkSync} from 'node:fs';
import {join,resolve,dirname,basename,sep} from 'node:path';
import {Client} from '@modelcontextprotocol/sdk/client/index.js';
import {StdioClientTransport} from '@modelcontextprotocol/sdk/client/stdio.js';
import {ControlHost} from '../src/control-host.js';
import {ControlClient} from '../src/control-client.js';
import {ControlFailure} from '../src/errors.js';
import {createClientCredential} from '../src/authority-state.js';
import {newCredential} from '../src/signatures.js';
import {writePrivateJson} from '../src/private-files.js';
import {hashJson} from '../src/json.js';
import {validate} from '../src/validation.js';
import type {EditorIdentityV2,EditorPairSpec,JsonValue,PermissionScope} from '../src/contracts.generated.js';
import {enrollOnline,grantOnline,grantRequest,operatorClient,provision} from './auth-helpers.js';
import {temporary,exitOf,packageRoot,failure} from './helpers.js';
import {editorUi} from './editor-ui-helper.js';
import {launchLinuxEditor} from './linux-editor-process.js';

const repository=resolve(process.env.NULLUS_AI_TEST_REPO_ROOT??'../..');
const editor=resolve(process.env.NULLUS_REAL_EDITOR??join(repository,'tmp/ai-p102-editor-build/install/Editor.exe'));
const report=resolve(process.env.NULLUS_REAL_EDITOR_REPORT??join(repository,'tmp/ai-p102-real-editor-result'+(process.platform==='win32'?'':'-'+process.platform)+'.json'));
const checks:Array<{name:string;result:'Passed'|'Failed';details?:unknown}>=[];
const directory=temporary(),children:ChildProcessWithoutNullStreams[]=[],logs:Record<string,string>={};
const projectsBase=join(repository,'tmp/ai-p102-e2e-projects');
let projectsRoot=join(projectsBase,basename(directory.root)),reuseLock:string|undefined;
const evidenceRoot=join(repository,'tmp/ai-p102-ui',basename(directory.root));
const state=join(directory.root,'host'),clientDirectory=join(directory.root,'agent');
let host:ControlHost|undefined,operator:ControlClient|undefined,agent:Awaited<ReturnType<typeof enrollOnline>>|undefined,mcp:Client|undefined;
let identity:ReturnType<typeof provision>,clientKey:ReturnType<typeof createClientCredential>,port=0;
const pause=(ms:number)=>new Promise(r=>setTimeout(r,ms));
const params=(v:unknown)=>v as Record<string,JsonValue>;
const ids=()=>({invocationId:randomUUID(),idempotencyKey:randomUUID()});
const environment=():Record<string,string>=>Object.fromEntries(['SystemRoot','WINDIR','TEMP','TMP','USERPROFILE','APPDATA','LOCALAPPDATA','PATH',...(process.platform==='linux'?['DISPLAY','XAUTHORITY','XDG_RUNTIME_DIR','DBUS_SESSION_BUS_ADDRESS','LD_LIBRARY_PATH','DXC_PATH','VK_ICD_FILENAMES','LP_NUM_THREADS','LANG','LC_ALL']:[])].filter(k=>process.env[k]).map(k=>[k,process.env[k]!]));
function passed(name:string,details?:unknown){checks.push({name,result:'Passed',...(details===undefined?{}:{details})});process.stdout.write(JSON.stringify({event:'acceptance_passed',name})+'\n');}
function alive(child:ChildProcessWithoutNullStreams){if(child.exitCode!==null||child.signalCode!==null)throw new Error('Real Editor exited before acceptance: '+JSON.stringify({pid:child.pid,code:child.exitCode,signal:child.signalCode}));}
async function waitFor<T>(work:()=>Promise<T>,accept:(v:T)=>boolean,seconds=40,child?:ChildProcessWithoutNullStreams):Promise<T>{
  const end=Date.now()+seconds*1000;let last:unknown;
  // Cold imports on software Vulkan can take minutes. Stay within the Host's
  // connection replay/rate budgets instead of flooding it while startup runs.
  const interval=seconds>=30?1000:200;
  while(Date.now()<end){if(child)alive(child);try{const value=await work();if(accept(value))return value;}catch(error){last=error;}await pause(interval);}
  throw new Error('Real Editor acceptance timed out: '+String(last));
}
async function tool(name:string,args:unknown):Promise<any>{
  const response=await mcp!.callTool({name,arguments:params(args)}),content=response.structuredContent as any;
  if(response.isError||!content?.ok){const error=validate('ControlError',content?.error);throw new ControlFailure(error.code,error.message,error.retryable);}
  return content.result.data;
}
async function refreshActors(){operator?.close();agent?.client.close();operator=await operatorClient(port,identity);if(agent)agent.client=await ControlClient.connect(port,{trust:identity.trust,credential:clientKey});}
async function makeGrant(scope:PermissionScope){
  await refreshActors();return grantOnline(operator!,agent!.client,grantRequest({scope}));
}
async function startHost(){host=new ControlHost({stateDirectory:state,...(port?{port}:{})});port=await host.start();}
async function stopHost(){operator?.close();agent?.client.close();await host?.close();host=undefined;}
async function pair(spec:EditorPairSpec){await refreshActors();await operator!.call('console_pair_editor',params({spec,requestHash:hashJson(spec)}));}
async function bind(target:EditorIdentityV2){
  const grant=await makeGrant({projectId:target.projectId,workspaceId:target.workspaceId,editorInstanceId:target.instanceId,sessionGeneration:target.sessionGeneration,toolIds:['editor_bind_instance','editor_get_status','editor_get_capabilities','editor_get_readiness','editor_get_scene'],resources:[{kind:'EditorInstance',resourceId:target.instanceId}],permissionClass:'ReadOnly'});
  const base=()=>({grantId:grant.grant.grantId,instanceId:target.instanceId,sessionGeneration:target.sessionGeneration,...ids()});
  const binding=await tool('editor_bind_instance',base());
  return {grant,base,binding,query:(name:string)=>tool(name,{...base(),bindingId:binding.bindingId})};
}
async function closeEditor(child:ChildProcessWithoutNullStreams){
  alive(child);await editorUi(child,editor,'Close');
  const end=Date.now()+20000;
  while(child.exitCode===null&&child.signalCode===null&&Date.now()<end){
    await pause(300);if(child.exitCode!==null||child.signalCode!==null)break;
    // An explicit No button discards only the disposable test scene. This is
    // never used for a user project or an Editor not created by this runner.
    try{await editorUi(child,editor,'Discard');}catch{/* no save dialog */}
  }
  assert.equal(child.signalCode,null,'Normal Editor close must not require forced termination.');assert.equal(child.exitCode,0,'Real Editor did not finish clean shutdown.');
}
async function windowProof(child:ChildProcessWithoutNullStreams,name:string){
  await waitFor(()=>editorUi(child,editor,'Inspect'),v=>v.responsive,60,child);
  // Normalize the pointer before the baseline: a newly selected hierarchy row
  // may be hovered, which legitimately changes this region when the menu opens.
  const baselineWindow=await editorUi(child,editor,'Inspect');
  const emptyBarX=baselineWindow.window.Bounds.Right-baselineWindow.window.Bounds.Left-40;
  await editorUi(child,editor,'ClickOwned',['-X',String(emptyBarX),'-Y','12']);
  const before=join(evidenceRoot,name+'-before.png'),menu=join(evidenceRoot,name+'-menu.png'),after=join(evidenceRoot,name+'-after.png');
  // The native driver captures and clicks only the pinned Editor client area.
  let initial;let previousHash:string|undefined;
  try{initial=await waitFor(()=>editorUi(child,editor,'CaptureOwned',['-Output',before]),value=>{
    const hash=value.capture?.menuRegionHash,stable=hash!==undefined&&hash===previousHash;previousHash=hash;
    return !!value.capture&&value.capture.visibleContent!==false&&stable;
  },15,child);}
  catch{throw new Error('Real Editor UI remained blank or unavailable; graphical baseline acceptance did not complete.');}
  assert.ok(initial.capture?.menuRegionHash,'Owned capture must report the fixed menu region.');
  await editorUi(child,editor,'ClickOwned',['-X','20','-Y','12']);
  const opened=await waitFor(()=>editorUi(child,editor,'CaptureOwned',['-Output',menu]),v=>{
    if(!v.capture||v.capture.menuRegionHash===initial.capture!.menuRegionHash)return false;
    const samples=v.capture.menuRegionSamples,baseline=initial.capture!.menuRegionSamples;
    // A focused/hovered hierarchy row alone cannot masquerade as an open menu.
    return !samples||!baseline||samples.filter((color,index)=>color!==baseline[index]).length/samples.length>=0.15;
  },15,child);
  // A click in the empty right end of the owned menu bar closes the popup.
  // Wait for the actual rendered region to return, rather than sleeping once
  // or accepting animation/FPS changes elsewhere in the client area.
  await editorUi(child,editor,'ClickOwned',['-X',String(initial.capture.clientWidth-40),'-Y','12']);
  const closed=await waitFor(()=>editorUi(child,editor,'CaptureOwned',['-Output',after]),v=>v.capture?.menuRegionHash===initial.capture!.menuRegionHash,15,child);
  assert.notEqual(opened.capture!.menuRegionHash,initial.capture.menuRegionHash);assert.equal(closed.capture!.menuRegionHash,initial.capture.menuRegionHash);
  return {before,menu,after,input:process.platform==='linux'?'XTEST on private Xvfb owned window':'Owned HWND mouse messages',capture:process.platform==='linux'?'XGetImage client area':'PrintWindow client area',menuEvidence:{region:initial.capture.menuRegion,before:initial.capture.menuRegionHash,opened:opened.capture!.menuRegionHash,closed:closed.capture!.menuRegionHash}};
}
async function sampleEditor(child:ChildProcessWithoutNullStreams){
  await pause(2000);const first=await editorUi(child,editor,'Inspect');await pause(3000);const last=await editorUi(child,editor,'Inspect');
  const wallSeconds=(Date.parse(last.observedAt)-Date.parse(first.observedAt))/1000;
  return {wallSeconds,cpuSeconds:last.cpuSeconds!-first.cpuSeconds!,cpuCoreEquivalent:(last.cpuSeconds!-first.cpuSeconds!)/wallSeconds,privateBytes:last.privateBytes,residentBytes:last.residentBytes};
}

try{
  assert.ok(['win32','linux'].includes(process.platform),'Real peer/UI acceptance requires a supported native UI driver.');assert.ok(existsSync(editor),'A compatible independent real Editor is required.');
  if(process.env.NULLUS_AI_E2E_REUSE_ROOT){
    const owned=realpathSync(process.env.NULLUS_AI_E2E_REUSE_ROOT);
    assert.ok(owned.startsWith(realpathSync(projectsBase)+sep)&&basename(owned).startsWith('nullus-ai-test-'),'Only an existing owned disposable fixture can be reused.');
    for(const name of ['AiBridgeOne','AiBridgeTwo'])for(const path of [join(owned,name),join(owned,name,name+'.nullus')])assert.ok(!lstatSync(path).isSymbolicLink(),'Fixture links are not allowed.');
    const lock=join(owned,'.p102-acceptance.lock');writeFileSync(lock,String(process.pid),{flag:'wx',mode:0o600});reuseLock=lock;projectsRoot=owned;
  }
  identity=provision(state);clientKey=createClientCredential(clientDirectory);await startHost();
  agent=await enrollOnline(port,identity,clientKey,'real-editor-acceptance');operator=await operatorClient(port,identity);
  mcp=new Client({name:'nullus-real-editor-acceptance',version:'1.0.0'},{capabilities:{}});
  await mcp.connect(new StdioClientTransport({command:process.execPath,args:[join(packageRoot,'dist/src/adapter-main.js'),'--port',String(port),'--trust',identity.trustPath,'--credential',join(clientDirectory,'client-key.json')],env:environment(),stderr:'pipe'}));
  assert.equal((await mcp.listTools()).tools.filter(t=>t.name.startsWith('editor_')).length,9);
  passed('MCP SDK initializes against the real Host and discovers the nine scoped Editor tools');
  const imageHash='sha256:'+createHash('sha256').update(readFileSync(editor)).digest('hex');
  async function prepare(name:string){
    const root=join(projectsRoot,name);mkdirSync(join(root,'Assets'),{recursive:true});
    const projectFile=join(root,name+'.nullus');writeFileSync(projectFile,'graphics_backend='+(process.platform==='win32'?'DX12':'Vulkan')+'\nvsync=true\nlast_opened_scene=\ncsharp_debugging=false\ngenerate_mesh_distance_fields=false\n');
    const canonical=realpathSync(projectFile).replaceAll('\\','/');
    const projectId=createHash('sha256').update(process.platform==='win32'?canonical.toLowerCase():canonical).digest('hex'),key=newCredential();
    const spec=validate('EditorPairSpec',{schemaVersion:2,publicKey:key.publicKey,projectId,workspaceId:null,imageHash,expiresAt:new Date(Date.now()+3600000).toISOString()});
    await pair(spec);const config=join(directory.root,name+'-bridge.json');writePrivateJson(config,{schemaVersion:2,port,trust:identity.trust,credential:key});
    const discovery=await makeGrant({projectId,workspaceId:null,editorInstanceId:null,sessionGeneration:null,toolIds:['editor_get_instances'],resources:[{kind:'EditorProject',resourceId:projectId}],permissionClass:'ReadOnly'});
    const discover=()=>tool('editor_get_instances',{grantId:discovery.grant.grantId,projectId,...ids()});
    let serial=0;
    const launch=(enabled=true)=>{
      const env=environment();if(enabled)env.NULLUS_EDITOR_BRIDGE_CONFIG=config;const logName=name+'-'+(++serial);
      if(process.platform==='linux')env.XDG_SESSION_TYPE='x11';
      const child=process.platform==='linux'?launchLinuxEditor(editor,projectFile,dirname(editor),env,repository):spawn(editor,['--no-renderdoc',projectFile],{cwd:dirname(editor),windowsHide:true,env,stdio:'pipe'});children.push(child);logs[logName]='';
      for(const stream of [child.stdout,child.stderr])stream.on('data',b=>{logs[logName]+=String(b);});
      child.on('error',e=>{logs[logName]+='\nPROCESS ERROR: '+String(e);});child.on('exit',(code,signal)=>{logs[logName]+='\nPROCESS EXIT: '+JSON.stringify({code,signal});});return child;
    };
    return {projectId,spec,discover,launch};
  }
  const one=await prepare('AiBridgeOne'),two=await prepare('AiBridgeTwo');
  assert.deepEqual((await one.discover()).instances,[]);
  const absent=await bindMissing(one.projectId);await assert.rejects(()=>tool('editor_get_status',{...absent,bindingId:randomUUID()}),failure('EditorUnavailable'));
  passed('A: no Editor yields no invented instance/Ready and an authorized query reports EditorUnavailable');
  const started=Date.now(),first=one.launch();
  const initialList=await waitFor(one.discover,v=>v.instances.some((i:any)=>i.ipcConnected&&i.mainThreadResponsive),180,first);
  const initial=validate('EditorIdentityV2',initialList.instances.find((i:any)=>i.ipcConnected).identity),firstBinding=await bind(initial);
  const ready=await waitFor(()=>firstBinding.query('editor_get_readiness'),v=>v.readiness.servicesReady&&v.readiness.windowShown&&['Ready','Degraded'].includes(v.readiness.state),60,first);
  assert.equal(ready.source,'EditorMainThread');const caps=await firstBinding.query('editor_get_capabilities');assert.equal(caps.manifest.tools.length,7);
  passed('B: real Editor registers, binds and verifies TypeScript permits on its main thread',{identity:initial,readiness:ready,startupToReadyMs:Date.now()-started});
  const sceneOverview=await firstBinding.query('editor_get_scene');
  assert.ok(sceneOverview.read.sceneId);const sceneId=sceneOverview.read.sceneId,sceneRevision=sceneOverview.read.revision;
  await refreshActors();
  const sceneGrant=await grantOnline(operator!,agent!.client,grantRequest({taskId:firstBinding.grant.grant.taskId,
    scope:{projectId:initial.projectId,workspaceId:initial.workspaceId,editorInstanceId:initial.instanceId,sessionGeneration:initial.sessionGeneration,
      toolIds:['editor_get_scene_hierarchy','editor_get_selection','editor_get_object'],resources:[{kind:'Scene',resourceId:sceneId}],permissionClass:'ReadOnly'}}));
  const sceneBase=()=>({...firstBinding.base(),grantId:sceneGrant.grant.grantId,bindingId:firstBinding.binding.bindingId});
  const sceneQuery=(name:string,parameters:unknown)=>tool(name,{...sceneBase(),parameters});
  const page={sceneId,expectedRevision:sceneRevision,offset:0,limit:2};
  const hierarchy=await sceneQuery('editor_get_scene_hierarchy',page);
  assert.equal(hierarchy.source,'EditorMainThread');assert.equal(hierarchy.read.contentTrust,'UntrustedProjectData');
  assert.ok(hierarchy.read.total>=4);assert.equal(hierarchy.read.items.length,2);assert.equal(hierarchy.read.nextOffset,2);
  const secondPage=await sceneQuery('editor_get_scene_hierarchy',{...page,offset:2});
  assert.ok(secondPage.read.items.length>0);assert.equal(secondPage.read.revision,sceneRevision);
  const known=[...hierarchy.read.items,...secondPage.read.items];
  const firstObject=await sceneQuery('editor_get_object',{sceneId,expectedRevision:sceneRevision,objectId:known[0].objectId,expectedObjectRevision:null});
  assert.equal(firstObject.read.object.coverage,'NativeAllowlist');
  assert.ok(firstObject.read.object.components.some((component:any)=>component.typeName.includes('TransformComponent')&&component.properties.some((property:any)=>property.path==='localPosition')));
  passed('P1-03: real current scene, paged hierarchy, component metadata and native property values traverse MCP/Host/C++',{sceneOverview,hierarchy,secondPage,firstObject});
  // Own-window UI changes selection, never a production engine write tool.
  await editorUi(first,editor,'ClickOwned',['-X','110','-Y','158']);
  const selected=await waitFor(()=>sceneQuery('editor_get_selection',{...page,offset:0,limit:32,expectedSelectionRevision:null}),
    value=>value.read.items.length>0&&known.some((node:any)=>value.read.items.includes(node.objectId)),15,first);
  assert.ok(selected.read.items.includes(selected.read.activeObjectId));
  const selectedObject=await sceneQuery('editor_get_object',{sceneId,expectedRevision:sceneRevision,objectId:selected.read.activeObjectId,expectedObjectRevision:null});
  const selectedCapture=join(evidenceRoot,'p103-selection.png');await editorUi(first,editor,'CaptureOwned',['-Output',selectedCapture]);
  passed('P1-03: native mouse selection agrees with main-thread selection IDs and selected-object properties',{selected,selectedObject,selectedCapture});
  await assert.rejects(()=>sceneQuery('editor_get_scene_hierarchy',{...page,sceneId:randomUUID()}),failure('ScopeMismatch'));
  await assert.rejects(()=>sceneQuery('editor_get_scene_hierarchy',{...page,expectedRevision:'sha256:'+'0'.repeat(64)}),failure('RevisionConflict'));
  await assert.rejects(()=>sceneQuery('editor_get_object',{sceneId,expectedRevision:sceneRevision,objectId:'object:2147483647:4294967295',expectedObjectRevision:null}),failure('ObjectUnavailable'));
  await refreshActors();await operator!.call('console_revoke_grant',{id:sceneGrant.grant.grantId,expectedRevision:1,action:'Revoke'});
  await assert.rejects(()=>sceneQuery('editor_get_scene_hierarchy',page),failure('GrantUnavailable'));
  passed('P1-03: real scene reads reject cross-scene scope, stale revisions, missing objects and revoked grants');
  const uiEvidence=await windowProof(first,'enabled');await firstBinding.query('editor_get_status');passed('Real Editor remains interactive through a native mouse/menu action',uiEvidence);
  const enabledSample=await sampleEditor(first);
  for(const name of ['test_write','scene_create','shell','development_build']){
    const result=await mcp.callTool({name,arguments:{approved:true}});assert.equal(result.isError,true);
  }
  passed('Real Editor session exposes no test write, scene write, shell or build tool');
  const observeStall=async()=>{
    const observation=await one.discover();
    process.stdout.write(JSON.stringify({event:'stall_observation',instances:observation.instances.map((i:any)=>({state:i.state,ipcConnected:i.ipcConnected,heartbeat:i.heartbeat,transportHeartbeat:i.transportHeartbeat,generation:i.identity.sessionGeneration}))})+'\n');
    return observation;
  };
  const paused=editorUi(first,editor,'StallMain',['-DurationMs',process.platform==='linux'?'5000':'4200']);
  const stalled=await waitFor(observeStall,v=>v.instances.some((i:any)=>i.state==='Unresponsive'&&i.ipcConnected),8,first);
  const frozen=stalled.instances.find((i:any)=>i.state==='Unresponsive');
  const progressing=await waitFor(observeStall,v=>v.instances.some((i:any)=>i.heartbeat===frozen.heartbeat&&i.transportHeartbeat>frozen.transportHeartbeat&&i.ipcConnected),3,first);
  await assert.rejects(()=>firstBinding.query('editor_get_status'),failure('EditorUnresponsive'));await paused;
  await waitFor(one.discover,v=>v.instances.some((i:any)=>i.mainThreadResponsive),10,first);
  passed('Real main thread stall is detected while authenticated IPC polls continue',{frozen,progressing:progressing.instances[0]});
  const second=two.launch(),secondList=await waitFor(two.discover,v=>v.instances.some((i:any)=>i.ipcConnected&&i.mainThreadResponsive),180,second);
  const secondIdentity=validate('EditorIdentityV2',secondList.instances.find((i:any)=>i.ipcConnected).identity),secondBinding=await bind(secondIdentity);
  assert.notEqual(secondIdentity.instanceId,initial.instanceId);assert.notEqual(secondIdentity.projectId,initial.projectId);assert.equal((await one.discover()).instances.length,1);await secondBinding.query('editor_get_status');
  passed('C: two real Editors/projects remain distinct and independently bound',{secondIdentity});
  await closeEditor(second);await waitFor(two.discover,v=>v.instances.some((i:any)=>i.state==='Exited'));await assert.rejects(()=>secondBinding.query('editor_get_status'),failure('EditorUnavailable'));await firstBinding.query('editor_get_status');
  passed('C: normal close unregisters only the owned Editor; its stale binding fails and the other stays live');
  const revoked=firstBinding.grant.grant.grantId;await refreshActors();await operator!.call('console_revoke_grant',{id:revoked,expectedRevision:1,action:'Revoke'});await assert.rejects(()=>firstBinding.query('editor_get_status'),failure('GrantUnavailable'));
  await stopHost();assert.equal((await editorUi(first,editor,'Inspect')).responsive,true);await startHost();await refreshActors();
  const reconnect=await waitFor(one.discover,v=>v.instances.some((i:any)=>i.ipcConnected&&i.mainThreadResponsive&&i.identity.sessionGeneration>initial.sessionGeneration),60,first);
  const current=validate('EditorIdentityV2',reconnect.instances.find((i:any)=>i.ipcConnected).identity);assert.equal(current.instanceId,initial.instanceId);
  await assert.rejects(()=>tool('editor_bind_instance',firstBinding.base()));assert.equal(validate('GrantRecord',await operator!.call('console_grant',{id:revoked})).status,'Revoked');
  const currentBinding=await bind(current);await currentBinding.query('editor_get_readiness');passed('D: Host restart reauthenticates, advances generation, preserves revocation and invalidates old binding');
  await closeEditor(first);await waitFor(one.discover,v=>v.instances.some((i:any)=>i.state==='Exited'));await stopHost();
  const earlyStarted=Date.now(),early=two.launch();await waitFor(()=>editorUi(early,editor,'Inspect'),v=>v.responsive,180,early);const enabledWarmWindowMs=Date.now()-earlyStarted;
  const earlyUi=await windowProof(early,'host-absent');await startHost();await refreshActors();
  const lateList=await waitFor(two.discover,v=>v.instances.some((i:any)=>i.ipcConnected&&i.mainThreadResponsive),60,early);
  const lateIdentity=validate('EditorIdentityV2',lateList.instances.find((i:any)=>i.ipcConnected).identity);assert.notEqual(lateIdentity.instanceId,secondIdentity.instanceId);
  await assert.rejects(()=>secondBinding.query('editor_get_status'));const lateBinding=await bind(lateIdentity);await lateBinding.query('editor_get_capabilities');
  passed('Editor starts and remains interactive before Host; later authenticated registration uses a new instance',earlyUi);
  early.kill('SIGKILL');await exitOf(early);await waitFor(two.discover,v=>v.instances.some((i:any)=>i.identity.instanceId===lateIdentity.instanceId&&i.state==='Crashed'));await assert.rejects(()=>lateBinding.query('editor_get_status'),failure('EditorUnavailable'));
  passed('Real Editor process crash is distinguished from clean unregister and invalidates binding');
  await stopHost();const disabledStarted=Date.now(),disabled=one.launch(false);const disabledEvidence=await waitFor(()=>editorUi(disabled,editor,'Inspect'),v=>v.responsive,180,disabled);const disabledWarmWindowMs=Date.now()-disabledStarted;
  const disabledUi=await windowProof(disabled,'disabled'),disabledSample=await sampleEditor(disabled);await startHost();await refreshActors();const noBridge=await waitFor(one.discover,v=>v.instances.length===0,15,disabled);assert.deepEqual(noBridge.instances,[]);await closeEditor(disabled);
  passed('E: Bridge disabled Editor runs/interacts/closes with no Host; later Host discovers no fake instance',{disabledEvidence,disabledUi});
  passed('Observed startup/process resource samples for the enabled and disabled real Editor',{enabledWarmWindowMs,disabledWarmWindowMs,enabledSample,disabledSample,limitation:'One empty-scene sample per mode and different disposable projects; not a controlled GPU/frame-time benchmark.'});
  async function bindMissing(projectId:string){const instanceId=randomUUID();const grant=await makeGrant({projectId,workspaceId:null,editorInstanceId:instanceId,sessionGeneration:1,toolIds:['editor_get_status'],resources:[{kind:'EditorInstance',resourceId:instanceId}],permissionClass:'ReadOnly'});return {grantId:grant.grant.grantId,instanceId,sessionGeneration:1,...ids()};}
}catch(error){checks.push({name:'Real Editor acceptance',result:'Failed',details:String(error)});process.exitCode=1;}
finally{
  for(const child of children){if(child.exitCode===null&&child.signalCode===null)child.kill('SIGKILL');await exitOf(child);}await mcp?.close();operator?.close();agent?.client.close();await host?.close();
  writeFileSync(report,JSON.stringify({kind:'NullusRealEditorAcceptance',platform:process.platform,status:process.exitCode===1?'Failed':'Passed',editor,fixture:{root:projectsRoot,cache:reuseLock?'ReusedOwnedFixture':'FreshDisposable'},recordedAt:new Date().toISOString(),checks,logs},null,2)+'\n');process.stdout.write(JSON.stringify({report,checks},null,2)+'\n');directory.cleanup();if(reuseLock)unlinkSync(reuseLock);
}
