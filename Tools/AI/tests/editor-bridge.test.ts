import {test} from 'node:test';
import assert from 'node:assert/strict';
import {spawn,type ChildProcessWithoutNullStreams} from 'node:child_process';
import {createHash,randomUUID} from 'node:crypto';
import {readFileSync} from 'node:fs';
import {join,resolve} from 'node:path';
import {ControlHost} from '../src/control-host.js';
import {ControlClient} from '../src/control-client.js';
import {newCredential} from '../src/signatures.js';
import {hashJson} from '../src/json.js';
import {validate} from '../src/validation.js';
import {writePrivateJson} from '../src/private-files.js';
import {handshake} from '../src/version.js';
import {Client} from '@modelcontextprotocol/sdk/client/index.js';
import {StdioClientTransport} from '@modelcontextprotocol/sdk/client/stdio.js';
import type {EditorPairSpec,JsonValue} from '../src/contracts.generated.js';
import {enrollOnline,grantOnline,grantRequest,operatorClient,provision} from './auth-helpers.js';
import {temporary,failure,exitOf,logCapture,packageRoot} from './helpers.js';

const executable=process.env.NULLUS_CPP_BRIDGE_PROBE??resolve(process.platform==='win32'?'../../tmp/ai-p102-cpp-tests/Release/NullusBridgeTransportProbe.exe':'../../tmp/ai-p102-cpp-tests/NullusBridgeTransportProbe');
const params=(value:unknown)=>value as Record<string,JsonValue>;
const data=(value:unknown)=>validate('EditorReply',value).data as Record<string,any>;
const pause=(ms:number)=>new Promise(r=>setTimeout(r,ms));
async function until<T>(work:()=>Promise<T>,accept:(v:T)=>boolean,timeout=18000):Promise<T>{
  const limit=Date.now()+timeout;let last:unknown;
  while(Date.now()<limit){try{const result=await work();if(accept(result))return result;last=JSON.stringify(result);}catch(e){last=e;}await pause(100);}
  throw new Error('Timed out waiting for native Bridge: '+String(last));
}
test('real native transport (not Editor E2E): pairing, scopes, main-thread evidence, stall, multi-project, revocation and Host restart',async t=>{
  assert.ok(['win32','linux','darwin'].includes(process.platform),'A supported OS peer attestation backend is required.');
  const dir=temporary(),state=join(dir.root,'state'),identity=provision(state),logs=logCapture(),agentKey=newCredential(),credentialPath=join(dir.root,'mcp-client.json');
  // ACL provisioning is intentionally finished before this in-process Host
  // starts; a synchronous OS helper must not block its event loop mid-session.
  writePrivateJson(credentialPath,agentKey);
  let host=new ControlHost({stateDirectory:state,logger:logs.logger});const port=await host.start();
  const operator=await operatorClient(port,identity),agent=await enrollOnline(port,identity,agentKey);const children:ChildProcessWithoutNullStreams[]=[];let nativeLogs='';
  const imageHash='sha256:'+createHash('sha256').update(readFileSync(executable)).digest('hex');
  async function startProbe(projectId:string,index:number){
    const key=newCredential(),config=join(dir.root,'bridge-'+index+'.json');writePrivateJson(config,{schemaVersion:2,port,trust:identity.trust,credential:key});
    const spec:EditorPairSpec={schemaVersion:2,publicKey:key.publicKey,projectId,workspaceId:null,imageHash,expiresAt:new Date(Date.now()+600000).toISOString()};
    await operator.call('console_pair_editor',params({spec,requestHash:hashJson(spec)}));
    const child=spawn(executable,[config,projectId],{windowsHide:true,stdio:'pipe',env:{...(process.env.SystemRoot?{SystemRoot:process.env.SystemRoot}:{}),...(process.env.TEMP?{TEMP:process.env.TEMP}:{})}});children.push(child);child.stderr.on('data',b=>{nativeLogs+=String(b);});
    const request=grantRequest({scope:{projectId,workspaceId:null,editorInstanceId:null,sessionGeneration:null,toolIds:['editor_get_instances'],resources:[{kind:'EditorProject',resourceId:projectId}],permissionClass:'ReadOnly'}});
    const discovery=await grantOnline(operator,agent.client,request);
    const list=async(client=agent.client)=>data(await client.call('editor_get_instances',{grantId:discovery.grant.grantId,projectId,invocationId:randomUUID(),idempotencyKey:randomUUID()}));
    const found=await until(list,x=>x.instances.some((i:any)=>i.ipcConnected&&i.mainThreadResponsive));
    const observed=found.instances.find((i:any)=>i.ipcConnected);return {child,key,discovery,list,observed};
  }
  let one:Awaited<ReturnType<typeof startProbe>>|undefined,two:Awaited<ReturnType<typeof startProbe>>|undefined;
  try{
    await t.test('Agent cannot pair an Editor or authenticate as an unpaired Editor',async()=>{
      await assert.rejects(()=>agent.client.call('console_pair_editor',{}),failure('PermissionDenied'));
      await assert.rejects(()=>ControlClient.connect(port,{trust:identity.trust,credential:newCredential(),role:'editor',component:handshake('editor-bridge')}),failure('PeerUnverified'));
    });
    await t.test('operator pairing rejects changed review digests and reused Agent keys',async()=>{
      const spec={schemaVersion:2,publicKey:agent.key.publicKey,projectId:'project-one',workspaceId:null,imageHash,expiresAt:new Date(Date.now()+600000).toISOString()};
      await assert.rejects(()=>operator.call('console_pair_editor',params({spec,requestHash:'sha256:'+'0'.repeat(64)})),failure('ApprovalConflict'));
      await assert.rejects(()=>operator.call('console_pair_editor',params({spec,requestHash:hashJson(spec)})),failure('PermissionDenied'));
    });
    one=await startProbe('project-one',1);const instance=one.observed.identity;
    await t.test('a key holder cannot claim another process PID or executable on its own socket',async()=>{
      const impostor=await ControlClient.connect(port,{trust:identity.trust,credential:one!.key,role:'editor',component:handshake('editor-bridge')});
      try{await assert.rejects(()=>impostor.call('editor_register',params({identity:{...instance,instanceId:randomUUID(),sessionGeneration:instance.sessionGeneration+1},manifest:{schemaVersion:2,version:2,tools:['editor_get_status','editor_get_capabilities','editor_get_readiness'].map(toolId=>({toolId,permissionClass:'ReadOnly',requires:'MainThread'}))}})),failure('PeerUnverified'));}finally{impostor.close();}
    });
    const scope={projectId:'project-one',workspaceId:null,editorInstanceId:instance.instanceId,sessionGeneration:instance.sessionGeneration,toolIds:['editor_bind_instance','editor_get_status','editor_get_capabilities','editor_get_readiness'],resources:[{kind:'EditorInstance' as const,resourceId:instance.instanceId}],permissionClass:'ReadOnly' as const};
    const grant=await grantOnline(operator,agent.client,grantRequest({scope}));
    const base=()=>({grantId:grant.grant.grantId,instanceId:instance.instanceId,sessionGeneration:instance.sessionGeneration,invocationId:randomUUID(),idempotencyKey:randomUUID()});
    const bindRequest=base(),bound=data(await agent.client.call('editor_bind_instance',bindRequest));
    assert.deepEqual(data(await agent.client.call('editor_bind_instance',bindRequest)),bound);
    const query=async(method:string,args=base())=>{try{return data(await agent.client.call(method,{...args,bindingId:bound.bindingId}));}catch(error){t.diagnostic(nativeLogs);throw error;}};
    await t.test('official MCP SDK calls all five Editor tools through the native fixture with output schemas',async()=>{
      const transport=new StdioClientTransport({command:process.execPath,args:[join(packageRoot,'dist/src/adapter-main.js'),'--port',String(port),'--trust',identity.trustPath,'--credential',credentialPath],stderr:'pipe'}),sdk=new Client({name:'native-bridge-contract-test',version:'1.0.0'},{capabilities:{}});
      async function call(name:string,args:unknown){const result=await sdk.callTool({name,arguments:params(args)});assert.notEqual(result.isError,true,JSON.stringify(result.structuredContent));return data((result.structuredContent as any).result);}
      try{
        await sdk.connect(transport);const discovered=await call('editor_get_instances',{grantId:one!.discovery.grant.grantId,projectId:'project-one',invocationId:randomUUID(),idempotencyKey:randomUUID()});assert.equal(discovered.instances.length,1);
        const binding=await call('editor_bind_instance',base());for(const tool of ['editor_get_status','editor_get_capabilities','editor_get_readiness'])assert.equal((await call(tool,{...base(),bindingId:binding.bindingId})).source,'EditorMainThread');
      }finally{await sdk.close();}
    });
    await t.test('status/readiness/capabilities come from the actual C++ main-thread dispatcher',async()=>{
      const before=await query('editor_get_status');await pause(100);const after=await query('editor_get_readiness');assert.equal(before.source,'EditorMainThread');assert.ok(after.heartbeat>before.heartbeat);assert.equal(after.readiness.state,'Degraded');assert.deepEqual(after.readiness.reasons,['ControlledTransportProbe_NotEditor']);
      const caps=await query('editor_get_capabilities');assert.equal(caps.manifest.tools.length,3);
    });
    await t.test('stalled main thread is Unresponsive while the IPC worker still polls',async()=>{
      one!.child.stdin.write('stall\n');const observation=await until(one!.list,x=>x.instances.some((i:any)=>i.ipcConnected&&i.state==='Unresponsive'));
      const frozen=observation.instances.find((i:any)=>i.state==='Unresponsive');
      await until(one!.list,x=>x.instances.some((i:any)=>i.ipcConnected&&i.heartbeat===frozen.heartbeat&&i.transportHeartbeat>frozen.transportHeartbeat));
      await assert.rejects(()=>query('editor_get_status'),failure('EditorUnresponsive'));
      await until(one!.list,x=>x.instances.some((i:any)=>i.mainThreadResponsive));
    });
    await t.test('request timeout cancels a queued delivery and later observations still work',async()=>{
      one!.child.stdin.write('stall\n');await pause(100);
      await assert.rejects(()=>agent.client.call('editor_get_status',{...base(),bindingId:bound.bindingId},new Date(Date.now()+150).toISOString()),failure('DeadlineExceeded'));
      // ControlClient closes on deadline. Authorization records and Editor survive.
    });
    agent.client.close();const recovered=await ControlClient.connect(port,{trust:identity.trust,credential:agent.key});
    await until(()=>one!.list(recovered),x=>x.instances.some((i:any)=>i.mainThreadResponsive));
    await t.test('old connection binding cannot be reused by the same Principal on a new session',async()=>{
      await assert.rejects(()=>recovered.call('editor_get_status',{...base(),bindingId:bound.bindingId}),failure('EditorBindingInvalid'));
    });
    // Use the recovered connection for subsequent fixture helper calls.
    agent.client=recovered;
    await t.test('active Agent revocation invalidates subsequent Editor invocations',async()=>{
      const denied=await grantOnline(operator,agent.client,grantRequest({scope}));
      const revokedBase={...base(),grantId:denied.grant.grantId};await agent.client.call('editor_bind_instance',revokedBase);
      await operator.call('console_revoke_grant',{id:denied.grant.grantId,expectedRevision:1,action:'Revoke'});
      await assert.rejects(()=>agent.client.call('editor_bind_instance',{...revokedBase,invocationId:randomUUID(),idempotencyKey:randomUUID()}),failure('GrantUnavailable'));
    });
    two=await startProbe('project-two',2);
    await t.test('two native processes and projects remain separate; discovery does not leak paths',async()=>{
      const listed=await one!.list();assert.equal(listed.instances.length,1);assert.notEqual(two!.observed.identity.instanceId,instance.instanceId);assert.equal(JSON.stringify(listed).includes(dir.root),false);
      await assert.rejects(()=>agent.client.call('editor_get_instances',{grantId:one!.discovery.grant.grantId,projectId:'project-two',invocationId:randomUUID(),idempotencyKey:randomUUID()}),failure('ScopeMismatch'));
      await assert.rejects(()=>agent.client.call('editor_bind_instance',{...base(),instanceId:two!.observed.identity.instanceId}),failure('ScopeMismatch'));
    });
    await t.test('clean native shutdown unregisters only its own Editor instance',async()=>{
      two!.child.stdin.end('stop\n');assert.equal((await exitOf(two!.child)).code,0,nativeLogs);
      const exited=await until(two!.list,x=>x.instances.some((i:any)=>i.state==='Exited'));
      assert.equal(exited.instances[0].ipcConnected,false);assert.ok((await one!.list()).instances[0].ipcConnected);
    });
    await t.test('Host restart reconnects the same native instance with a new generation and epoch',async()=>{
      const oldGeneration=instance.sessionGeneration;operator.close();agent.client.close();await host.close();host=new ControlHost({stateDirectory:state,port,logger:logs.logger});await host.start();
      agent.client=await ControlClient.connect(port,{trust:identity.trust,credential:agent.key});
      let listed;
      try{listed=await until(one!.list,x=>x.instances.some((i:any)=>i.ipcConnected&&i.mainThreadResponsive&&i.identity.sessionGeneration>oldGeneration));}
      catch(error){t.diagnostic(JSON.stringify({nativeLogs,exitCode:one!.child.exitCode,signal:one!.child.signalCode,hostEvents:logs.messages.slice(-16)}));throw error;}
      assert.equal(listed.instances[0].identity.instanceId,instance.instanceId);
      await assert.rejects(()=>agent.client.call('editor_bind_instance',base()),failure('EditorBindingInvalid'));
    });
    await t.test('native process crash is distinguished from graceful exit',async()=>{
      one!.child.kill('SIGKILL');await exitOf(one!.child);const list=await until(one!.list,x=>x.instances.some((i:any)=>i.state==='Crashed'));assert.equal(list.instances[0].ipcConnected,false);
    });
    await t.test('revoked Editor pairing survives a durable Host restart',async()=>{
      const reviewer=await operatorClient(port,identity);
      try{const spec={schemaVersion:2,publicKey:one!.key.publicKey,projectId:'project-one',workspaceId:null,imageHash,expiresAt:new Date(Date.now()+600000).toISOString()};await reviewer.call('console_revoke_editor',params(spec));}finally{reviewer.close();}
      agent.client.close();await host.close();host=new ControlHost({stateDirectory:state,port,logger:logs.logger});await host.start();
      await assert.rejects(()=>ControlClient.connect(port,{trust:identity.trust,credential:one!.key,role:'editor',component:handshake('editor-bridge')}),failure('PeerUnverified'));
    });
    assert.equal(nativeLogs.includes(identity.operator.privateKey),false);
  }finally{
    for(const c of children){c.kill('SIGKILL');await exitOf(c);}operator.close();agent.client.close();await host.close();dir.cleanup();
  }
});
