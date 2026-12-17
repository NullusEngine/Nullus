/** Registry response validation unit fixture; not Editor or native integration. */
import {test} from 'node:test';
import assert from 'node:assert/strict';
import {Socket} from 'node:net';
import {randomUUID} from 'node:crypto';
import {EditorRegistry} from '../src/editor-registry.js';
import {newCredential} from '../src/signatures.js';
import {hashJson} from '../src/json.js';
import {CORE_EDITOR_READS,SCENE_EDITOR_READS} from '../src/editor-tools.js';
import {validate} from '../src/validation.js';
import {authorityFixture,approve,enroll,grantRequest,nonce} from './auth-helpers.js';
import {failure} from './helpers.js';
import type {JsonValue,PermissionScope} from '../src/contracts.generated.js';
const object=(p:unknown)=>p as Record<string,JsonValue>;

test('Host rejects schema-valid cross-resource scene responses (unit routing fixture, NotEditor)',async t=>{
  for(const mismatch of ['scene','revision','object'])await t.test(mismatch,async()=>{
    const f=authorityFixture(),socket=new Socket();
    const registry=new EditorRegistry(f.db,f.authority,async()=>{});
    try{
      const actor=enroll(f.authority),editor=newCredential(),instanceId=randomUUID(),sceneId=randomUUID(),taskId=randomUUID();
      const connection=nonce(),agent={principalId:actor.principal.principalId,connectionNonce:nonce()},selector={instanceId,sessionGeneration:1};
      const hash='sha256:'+'a'.repeat(64),projectId='result-scope-unit';
      const spec={schemaVersion:2,publicKey:editor.publicKey,projectId,workspaceId:null,imageHash:hash,expiresAt:new Date(Date.now()+600000).toISOString()};
      registry.pair({spec,requestHash:hashJson(spec)});
      await registry.register(editor.publicKey,connection,socket,{identity:{schemaVersion:2,...selector,projectId,workspaceId:null,buildId:null,buildVerification:'Unverified',
        processId:process.pid,processStartedAt:new Date().toISOString(),imageHash:hash,capabilityVersion:{major:2,minor:0},bridgeProtocolVersion:{major:2,minor:0},launchNonce:nonce()},
        manifest:{schemaVersion:2,version:2,tools:[...CORE_EDITOR_READS,...SCENE_EDITOR_READS].map(toolId=>({toolId,permissionClass:'ReadOnly',requires:'MainThread'}))}});
      registry.poll(connection,{...selector,heartbeat:1,readiness:{state:'Degraded',projectLoaded:true,servicesReady:true,sceneLoaded:true,rendererAvailable:false,resourcesReady:false,windowShown:false,pendingResources:0,reasons:['UnitRoutingFixture_NotEditor']}});
      const scope:PermissionScope={projectId,workspaceId:null,editorInstanceId:instanceId,sessionGeneration:1,toolIds:['editor_bind_instance'],resources:[{kind:'EditorInstance',resourceId:instanceId}],permissionClass:'ReadOnly'};
      const issue=(scope:PermissionScope)=>{const request=grantRequest({taskId,scope});return f.authority.issueGrant(approve(f.authority,f.authority.requestGrant(actor.principal.principalId,request)).approvalId);};
      const bindingGrant=issue(scope),ids=()=>({invocationId:randomUUID(),idempotencyKey:randomUUID()});
      const bound=await registry.agent('editor_bind_instance',agent,{...selector,grantId:bindingGrant.grantId,...ids()},new Date(Date.now()+5000).toISOString());
      const bindingId=validate('EditorBindingData',bound.data).bindingId,tool=mismatch==='object'?'editor_get_object':'editor_get_scene_hierarchy';
      const grant=issue({...scope,toolIds:[tool],resources:[{kind:'Scene',resourceId:sceneId}]});
      const parameters=mismatch==='object'?{sceneId,expectedRevision:hash,objectId:'object:10:1',expectedObjectRevision:null}:{sceneId,expectedRevision:hash,offset:0,limit:1};
      const pending=registry.agent(tool,agent,{...selector,grantId:grant.grantId,bindingId,...ids(),parameters},new Date(Date.now()+5000).toISOString());
      const rejected=assert.rejects(pending,failure('ScopeMismatch'));
      const polled=registry.poll(connection,{...selector,heartbeat:2,readiness:{state:'Degraded',projectLoaded:true,servicesReady:true,sceneLoaded:true,rendererAvailable:false,resourcesReady:false,windowShown:false,pendingResources:0,reasons:['UnitRoutingFixture_NotEditor']}});
      const delivery=(polled.data as {commands:Array<{deliveryId:string}>}).commands[0]!;
      const read={contentTrust:'UntrustedProjectData',propertyPolicyVersion:1,sceneId:mismatch==='scene'?randomUUID():sceneId,revision:mismatch==='revision'?'sha256:'+'b'.repeat(64):hash,
        ...(mismatch==='object'?{objectRevision:hash,object:{objectId:'object:11:1',properties:[{path:'name',type:'String',value:'X'},{path:'active',type:'Boolean',value:true},{path:'tag',type:'String',value:'Untagged'},{path:'layer',type:'Integer',value:0}],components:[],textTruncated:false,coverage:'NativeAllowlist'}}:{items:[],total:0,nextOffset:null})};
      const result={source:'EditorMainThread',...selector,heartbeat:2,observedAt:new Date().toISOString(),resourcesReady:false,pendingResources:0,read};
      validate(mismatch==='object'?'SceneObjectReply':'SceneHierarchyReply',{schemaVersion:2,kind:'EditorReply',data:result});
      registry.complete(connection,{...selector,deliveryId:delivery.deliveryId,outcome:{ok:true,result:object(result),error:null}});
      await rejected;
    }finally{registry.close();socket.destroy();f.close();}
  });
});
