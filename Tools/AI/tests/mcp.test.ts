import { test } from 'node:test';
import assert from 'node:assert/strict';
import { randomUUID } from 'node:crypto';
import { join,resolve } from 'node:path';
import { createServer } from 'node:net';
import { Client } from '@modelcontextprotocol/sdk/client/index.js';
import { StdioClientTransport } from '@modelcontextprotocol/sdk/client/stdio.js';
import { OperationStore } from '../src/operation-store.js';
import { ControlDatabase } from '../src/database.js';
import { CapabilityAuthority } from '../src/capability-authority.js';
import { createClientCredential,loadAuthorityState } from '../src/authority-state.js';
import { MCP_PROTOCOL } from '../src/version.js';
import { MAX_MESSAGE_BYTES } from '../src/validation.js';
import { approve,enroll,grantRequest,provision } from './auth-helpers.js';
import { child,exitOf,launchHost,packageRoot,record,temporary } from './helpers.js';

class WireAdapter {
  readonly process;stdout='';stderr='';invalidStdout:string[]=[];private buffer='';
  private pending=new Map<number,{resolve:(value:any)=>void;reject:(error:unknown)=>void;timer:NodeJS.Timeout}>();
  constructor(port:number,trustPath:string,credentialPath:string){
    this.process=child('dist/src/adapter-main.js',['--port',String(port),'--trust',trustPath,'--credential',credentialPath],'');
    this.process.stderr.on('data',b=>{this.stderr+=String(b);});
    this.process.stdout.on('data',b=>{this.stdout+=String(b);this.buffer+=String(b);while(this.buffer.includes('\n')){
      const end=this.buffer.indexOf('\n'),line=this.buffer.slice(0,end);this.buffer=this.buffer.slice(end+1);
      try{const message=JSON.parse(line);if(message.jsonrpc!=='2.0')this.invalidStdout.push(line);if(typeof message.id==='number'){const entry=this.pending.get(message.id);if(entry){clearTimeout(entry.timer);this.pending.delete(message.id);entry.resolve(message);}}}catch{this.invalidStdout.push(line);}
    }});
    this.process.once('exit',()=>{for(const entry of this.pending.values()){clearTimeout(entry.timer);entry.reject(new Error('Adapter exited'));}this.pending.clear();});
  }
  call(id:number,method:string,params:unknown):Promise<any>{return new Promise((resolve,reject)=>{const timer=setTimeout(()=>{this.pending.delete(id);reject(new Error(`MCP timeout: ${this.stderr}`));},15000);this.pending.set(id,{resolve,reject,timer});this.process.stdin.write(JSON.stringify({jsonrpc:'2.0',id,method,params})+'\n');});}
  async initialize(){const response=await this.call(1,'initialize',{protocolVersion:MCP_PROTOCOL,clientInfo:{name:'wire-client',version:'1.0.0'},capabilities:{}});assert.equal(response.result.protocolVersion,MCP_PROTOCOL);this.process.stdin.write(JSON.stringify({jsonrpc:'2.0',method:'notifications/initialized'})+'\n');}
  async close(){this.process.stdin.end();assert.equal((await exitOf(this.process)).code,0,this.stderr);assert.equal(this.buffer,'');assert.deepEqual(this.invalidStdout,[]);}
}
function fixture(){
  const dir=temporary(),state=join(dir.root,'state'),identity=provision(state),clientRoot=join(dir.root,'client'),key=createClientCredential(clientRoot);
  const db=new ControlDatabase(state),authority=new CapabilityAuthority(db,loadAuthorityState(state)),actor=enroll(authority,key);
  const ledger=new OperationStore(db),operation=ledger.submitRecord(actor.principal.principalId,record()).operation;
  const req=grantRequest({taskId:operation.taskId,scope:{projectId:null,workspaceId:null,editorInstanceId:null,sessionGeneration:null,toolIds:['operations_get'],resources:[{kind:'Operation',resourceId:operation.operationId}],permissionClass:'ReadOnly'}});
  const grant=authority.issueGrant(approve(authority,authority.requestGrant(actor.principal.principalId,req)).approvalId);ledger.close();db.close();
  return {dir,state,identity,key,principal:actor.principal,operation,grant,credentialPath:join(clientRoot,'client-key.json')};
}
test('real MCP formal identity, tool discovery, scoped query, stdout purity and Adapter lifetime',async()=>{
  const f=fixture(),host=await launchHost(f.state,''),adapter=new WireAdapter(host.port,f.identity.trustPath,f.credentialPath);
  try{
    await adapter.initialize();const list=await adapter.call(2,'tools/list',{});
    assert.deepEqual(list.result.tools.map((t:{name:string})=>t.name).sort(),['authorization_get_grant','authorization_get_request','authorization_prepare_invocation','authorization_request','control_health','editor_bind_instance','editor_get_capabilities','editor_get_instances','editor_get_object','editor_get_readiness','editor_get_scene','editor_get_scene_hierarchy','editor_get_selection','editor_get_status','operations_get','principal_get_self']);
    assert.ok(!list.result.tools.some((t:{name:string})=>/console|approve|build|shell/.test(t.name)));
    const health=await adapter.call(3,'tools/call',{name:'control_health',arguments:{}});assert.equal(health.result.structuredContent.result.editorConnected,false);assert.equal(health.result.structuredContent.result.executionEnabled,false);
    const who=await adapter.call(4,'tools/call',{name:'principal_get_self',arguments:{}});assert.equal(who.result.structuredContent.result.principal.principalId,f.principal.principalId);
    const args={operationId:f.operation.operationId,grantId:f.grant.grantId,invocationId:randomUUID(),idempotencyKey:randomUUID()};
    const queried=await adapter.call(5,'tools/call',{name:'operations_get',arguments:args});assert.deepEqual(queried.result.structuredContent.result,f.operation);
    await adapter.close();assert.ok(adapter.stderr.includes('adapter_ready'));assert.ok(!adapter.stderr.includes(f.key.privateKey));assert.equal(host.stdout(),'');
    host.process.kill('SIGKILL');await exitOf(host.process);const store=new OperationStore(f.state);assert.deepEqual(store.get(f.principal.principalId,f.operation.operationId),f.operation);store.close();
  }finally{adapter.process.kill('SIGKILL');await exitOf(adapter.process);host.process.kill('SIGKILL');await exitOf(host.process);f.dir.cleanup();}
});
test('official pinned MCP SDK client discovers and calls the real registered Adapter',async()=>{
  const f=fixture(),host=await launchHost(f.state,'');
  const transport=new StdioClientTransport({command:process.execPath,args:[resolve(packageRoot,'dist/src/adapter-main.js'),'--port',String(host.port),'--trust',f.identity.trustPath,'--credential',f.credentialPath],stderr:'pipe'});
  const client=new Client({name:'sdk-client',version:'1.0.0'},{capabilities:{}});
  try{await client.connect(transport);assert.equal((await client.listTools()).tools.length,16);const result=await client.callTool({name:'principal_get_self',arguments:{}});assert.notEqual(result.isError,true);assert.equal((result.structuredContent as Record<string,unknown>).ok,true);}
  finally{await client.close();host.process.kill('SIGKILL');await exitOf(host.process);f.dir.cleanup();}
});
test('MCP denies self approval, identity spoofing, execution, invalid schema and deadlines',async()=>{
  const f=fixture(),host=await launchHost(f.state,''),adapter=new WireAdapter(host.port,f.identity.trustPath,f.credentialPath);
  try{
    await adapter.initialize();let id=2;
    for(const name of ['console_decide','approve','development_build','shell','editor_scene_create','operations_submit','operations_cancel']){const r=await adapter.call(id++,'tools/call',{name,arguments:{approved:true,principalId:f.principal.principalId}});assert.equal(r.result.isError,true);assert.equal(r.result.structuredContent.error.code,'PermissionDenied');}
    for(const args of [{principalId:f.principal.principalId},{approved:true},{deadline:'not-a-time'}]){const r=await adapter.call(id++,'tools/call',{name:'control_health',arguments:args});assert.equal(r.result.structuredContent.error.code,'InvalidSchema');}
    const exp=await adapter.call(id++,'tools/call',{name:'control_health',arguments:{deadline:new Date(Date.now()-1000).toISOString()}});assert.equal(exp.result.structuredContent.error.code,'DeadlineExceeded');
    const scoped=await adapter.call(id++,'tools/call',{name:'operations_get',arguments:{operationId:f.operation.operationId,grantId:randomUUID(),invocationId:randomUUID(),idempotencyKey:randomUUID()}});assert.equal(scoped.result.structuredContent.error.code,'GrantUnavailable');
    await adapter.close();
  }finally{adapter.process.kill('SIGKILL');await exitOf(adapter.process);host.process.kill('SIGKILL');await exitOf(host.process);f.dir.cleanup();}
});
test('unavailable Host, unsupported MCP versions and oversized input fail without stdout logs',async t=>{
  const f=fixture();const server=createServer();await new Promise<void>(resolve=>server.listen(0,'127.0.0.1',resolve));const address=server.address();assert.ok(address&&typeof address!=='string');const port=address.port;await new Promise<void>(resolve=>server.close(()=>resolve()));
  try{
    await t.test('Host is not automatically started',async()=>{
      const a=new WireAdapter(port,f.identity.trustPath,f.credentialPath);try{await a.initialize();const r=await a.call(2,'tools/call',{name:'control_health',arguments:{}});assert.equal(r.result.structuredContent.error.code,'HostUnavailable');await a.close();}finally{a.process.kill('SIGKILL');await exitOf(a.process);}
    });
    await t.test('MCP negotiation is pinned and initialization is mandatory',async()=>{
      const a=new WireAdapter(port,f.identity.trustPath,f.credentialPath);try{assert.equal((await a.call(1,'tools/list',{})).error.code,-32002);const r=await a.call(2,'initialize',{protocolVersion:'2099-01-01',clientInfo:{name:'test',version:'1.0.0'},capabilities:{}});assert.equal(r.error.code,-32602);await a.close();}finally{a.process.kill('SIGKILL');await exitOf(a.process);}
    });
    await t.test('oversized MCP input releases the Windows stdio pipe',async()=>{
      const a=new WireAdapter(port,f.identity.trustPath,f.credentialPath);try{await a.initialize();a.process.stdin.write('x'.repeat(MAX_MESSAGE_BYTES+1));assert.equal((await exitOf(a.process)).code,0,a.stderr);assert.deepEqual(a.invalidStdout,[]);assert.ok(a.stderr.includes('mcp_protocol_error'));}finally{a.process.kill('SIGKILL');await exitOf(a.process);}
    });
    await t.test('MCP local request flooding is bounded before Host work',async()=>{
      const a=new WireAdapter(port,f.identity.trustPath,f.credentialPath);try{await a.initialize();a.process.stdin.write(Array.from({length:100},(_,i)=>JSON.stringify({jsonrpc:'2.0',id:1000+i,method:'ping'})+'\n').join(''));assert.equal((await exitOf(a.process)).code,0,a.stderr);assert.ok(a.stderr.includes('RateLimited'));assert.ok(a.stdout.includes('RateLimited'));assert.deepEqual(a.invalidStdout,[]);}finally{a.process.kill('SIGKILL');await exitOf(a.process);}
    });
  }finally{f.dir.cleanup();}
});
