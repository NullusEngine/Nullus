/** Controlled C++ source over real IPC/MCP; explicitly not Editor integration. */
import {test} from 'node:test';
import assert from 'node:assert/strict';
import {spawn} from 'node:child_process';
import {createHash,randomUUID} from 'node:crypto';
import {readFileSync} from 'node:fs';
import {resolve,join} from 'node:path';
import {Client} from '@modelcontextprotocol/sdk/client/index.js';
import {StdioClientTransport} from '@modelcontextprotocol/sdk/client/stdio.js';
import {ControlHost} from '../src/control-host.js';
import {validate} from '../src/validation.js';
import {newCredential} from '../src/signatures.js';
import {writePrivateJson} from '../src/private-files.js';
import {hashJson} from '../src/json.js';
import type {JsonValue,PermissionScope} from '../src/contracts.generated.js';
import {provision,enrollOnline,operatorClient,grantOnline,grantRequest} from './auth-helpers.js';
import {temporary,exitOf,logCapture,packageRoot,failure} from './helpers.js';
const executable=process.env.NULLUS_CPP_BRIDGE_PROBE??resolve(process.platform==='win32'?'../../tmp/ai-p102-cpp-tests/Release/NullusBridgeTransportProbe.exe':'../../tmp/ai-p102-cpp-tests/NullusBridgeTransportProbe');
const parameters=(p:unknown)=>p as Record<string,JsonValue>;
const data=(p:unknown)=>validate('EditorReply',p).data as Record<string,any>;
const ids=()=>({invocationId:randomUUID(),idempotencyKey:randomUUID()});
const pause=(ms:number)=>new Promise(resolve=>setTimeout(resolve,ms));

test('controlled scene source through real MCP/Host/C++ enforces Scene and binding Task authorization (NotEditor)',async t=>{
  const dir=temporary(),state=join(dir.root,'host'),trust=provision(state),logs=logCapture();
  const host=new ControlHost({stateDirectory:state,logger:logs.logger}),port=await host.start();
  const operator=await operatorClient(port,trust),agent=await enrollOnline(port,trust),key=newCredential();
  const projectId='scene-transport-fixture',config=join(dir.root,'editor.json'),credential=join(dir.root,'agent.json');
  writePrivateJson(config,{schemaVersion:2,port,trust:trust.trust,credential:key});writePrivateJson(credential,agent.key);
  const spec={schemaVersion:2,publicKey:key.publicKey,projectId,workspaceId:null,imageHash:'sha256:'+createHash('sha256').update(readFileSync(executable)).digest('hex'),expiresAt:new Date(Date.now()+600000).toISOString()};
  await operator.call('console_pair_editor',parameters({spec,requestHash:hashJson(spec)}));
  const child=spawn(executable,[config,projectId,'--scene-fixture'],{stdio:'pipe',windowsHide:true,env:{...(process.env.SystemRoot?{SystemRoot:process.env.SystemRoot}:{}),...(process.env.TEMP?{TEMP:process.env.TEMP}:{})}});child.stdout.resume();child.stderr.resume();
  const sdk=new Client({name:'controlled-scene-transport-not-editor',version:'1.0.0'},{capabilities:{}});
  const transport=new StdioClientTransport({command:process.execPath,args:[join(packageRoot,'dist/src/adapter-main.js'),'--port',String(port),'--trust',trust.trustPath,'--credential',credential],stderr:'pipe'});
  try{
    const discovery=await grantOnline(operator,agent.client,grantRequest({scope:{projectId,workspaceId:null,editorInstanceId:null,sessionGeneration:null,toolIds:['editor_get_instances'],resources:[{kind:'EditorProject',resourceId:projectId}],permissionClass:'ReadOnly'}}));
    let instance:any;
    for(let i=0;i<100&&!instance;i++){
      const list=data(await agent.client.call('editor_get_instances',{grantId:discovery.grant.grantId,projectId,...ids()}));
      instance=list.instances.find((entry:any)=>entry.mainThreadResponsive)?.identity;if(!instance)await pause(100);
    }
    assert.ok(instance,'A real local C++ transport fixture must register.');
    const taskId=randomUUID(),scope:PermissionScope={projectId,workspaceId:null,editorInstanceId:instance.instanceId,sessionGeneration:instance.sessionGeneration,toolIds:['editor_bind_instance','editor_get_scene','editor_get_status','editor_get_capabilities'],resources:[{kind:'EditorInstance',resourceId:instance.instanceId}],permissionClass:'ReadOnly'};
    const bindingGrant=await grantOnline(operator,agent.client,grantRequest({taskId,scope}));
    await sdk.connect(transport);let bindingId:string;
    const base=(grantId=bindingGrant.grant.grantId)=>({grantId,instanceId:instance.instanceId,sessionGeneration:instance.sessionGeneration,...ids()});
    async function tool(name:string,p:unknown){const response=await sdk.callTool({name,arguments:parameters(p)});return response.structuredContent as any;}
    async function query(name:string,grantId:string,p?:unknown){const response=await tool(name,{...base(grantId),bindingId,...(p===undefined?{}:{parameters:p})});assert.equal(response.ok,true,JSON.stringify(response));return data(response.result);}
    const bound=await tool('editor_bind_instance',base());assert.equal(bound.ok,true);bindingId=data(bound.result).bindingId;
    const overview=await query('editor_get_scene',bindingGrant.grant.grantId),sceneId=overview.read.sceneId,revision=overview.read.revision;
    const sceneScope:PermissionScope={...scope,toolIds:['editor_get_scene_hierarchy','editor_get_selection','editor_get_object'],resources:[{kind:'Scene',resourceId:sceneId}]};
    const sceneGrant=await grantOnline(operator,agent.client,grantRequest({taskId,scope:sceneScope}));
    const page={sceneId,expectedRevision:revision,offset:0,limit:1};
    await t.test('SDK discovers nine fixed Editor tools and actual advertised read capabilities',async()=>{
      assert.equal((await sdk.listTools()).tools.filter(tool=>tool.name.startsWith('editor_')).length,9);
      const capabilities=await query('editor_get_capabilities',bindingGrant.grant.grantId);assert.equal(capabilities.manifest.tools.length,7);
    });
    await t.test('four scene tools retain scoped main-thread observations and strict output schemas',async()=>{
      const hierarchy=await query('editor_get_scene_hierarchy',sceneGrant.grant.grantId,page);
      assert.equal(hierarchy.source,'EditorMainThread');assert.equal(hierarchy.resourcesReady,false);assert.equal(hierarchy.pendingResources,0);
      assert.equal(hierarchy.read.nextOffset,1);assert.equal(hierarchy.read.items[0].name,'Root');
      const selected=await query('editor_get_selection',sceneGrant.grant.grantId,{...page,expectedSelectionRevision:null});
      assert.deepEqual(selected.read.items,['object:10:1']);
      const object=await query('editor_get_object',sceneGrant.grant.grantId,{sceneId,expectedRevision:revision,objectId:'object:10:1',expectedObjectRevision:null});
      assert.equal(object.read.object.coverage,'NativeAllowlist');assert.equal(object.read.contentTrust,'UntrustedProjectData');
    });
    await t.test('a Scene Grant cannot use another scene, Editor instance or stale hierarchy revision',async()=>{
      for(const [change,code] of [[{parameters:{...page,sceneId:randomUUID()}},'ScopeMismatch'],[{instanceId:randomUUID()},'ScopeMismatch'],[{parameters:{...page,expectedRevision:'sha256:'+'0'.repeat(64)}},'RevisionConflict']] as const){
        const overrides:Record<string,unknown>=change;
        const response=await tool('editor_get_scene_hierarchy',{...base(sceneGrant.grant.grantId),bindingId,parameters:page,...overrides});
        assert.equal(response.ok,false);assert.equal(response.error.code,code);
      }
    });
    await t.test('another Task cannot reuse the connection binding even for the same Scene',async()=>{
      const wrongTask=await grantOnline(operator,agent.client,grantRequest({taskId:randomUUID(),scope:sceneScope}));
      const response=await tool('editor_get_scene_hierarchy',{...base(wrongTask.grant.grantId),bindingId,parameters:page});assert.equal(response.error.code,'ScopeMismatch');
    });
    await t.test('a second Principal cannot use the Scene Grant',async()=>{
      const other=await enrollOnline(port,trust);try{await assert.rejects(()=>other.client.call('editor_get_scene_hierarchy',parameters({...base(sceneGrant.grant.grantId),bindingId,parameters:page})),failure('GrantUnavailable'));}finally{other.client.close();}
    });
    await t.test('model-provided identity, approval and arbitrary shell tools are denied',async()=>{
      const response=await tool('editor_get_object',{...base(sceneGrant.grant.grantId),bindingId,parameters:{sceneId,expectedRevision:revision,objectId:'object:10:1',expectedObjectRevision:null,approved:true}});assert.equal(response.error.code,'InvalidSchema');
      const denied=await sdk.callTool({name:'shell',arguments:{command:'read-credentials'}});assert.equal(denied.isError,true);
    });
    await t.test('revoking the original binding Grant blocks an otherwise active Scene Grant',async()=>{
      child.stdin.write('stall-short\n');await pause(100);
      const queued=tool('editor_get_scene_hierarchy',{...base(sceneGrant.grant.grantId),bindingId,parameters:page});
      await pause(150);await operator.call('console_revoke_grant',{id:bindingGrant.grant.grantId,expectedRevision:1,action:'Revoke'});
      const response=await queued;assert.equal(response.error.code,'GrantUnavailable');
      const later=await tool('editor_get_scene_hierarchy',{...base(sceneGrant.grant.grantId),bindingId,parameters:page});assert.equal(later.error.code,'GrantUnavailable');
    });
  }finally{
    await sdk.close();child.stdin.write('stop\n');await exitOf(child);agent.client.close();operator.close();await host.close();dir.cleanup();
  }
});
