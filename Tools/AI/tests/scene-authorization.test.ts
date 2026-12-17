import {test} from 'node:test';
import assert from 'node:assert/strict';
import {spawnSync} from 'node:child_process';
import {resolve} from 'node:path';
import {randomUUID} from 'node:crypto';
import {authorityFixture,approve,enroll,grantRequest,invocation,nonce} from './auth-helpers.js';
import type {VerificationTarget} from '../src/contracts.generated.js';
import {failure} from './helpers.js';
const binary=process.env.NULLUS_CPP_AUTH_PROBE??resolve(process.platform==='win32'?'../../tmp/ai-p102-cpp-tests/Release/NullusAutomationProbe.exe':'../../tmp/ai-p102-cpp-tests/NullusAutomationProbe');
function cpp(value:unknown):any{const result=spawnSync(binary,[],{input:JSON.stringify(value)+'\n',encoding:'utf8',timeout:10000,windowsHide:true});assert.equal(result.status,0,result.stderr);return JSON.parse(result.stdout);}
function setup(parameters:Record<string,import('../src/contracts.generated.js').JsonValue>={}){
  const f=authorityFixture(),actor=enroll(f.authority),instanceId=randomUUID();
  const request=grantRequest({scope:{projectId:'scene-authorization',workspaceId:null,editorInstanceId:instanceId,sessionGeneration:1,toolIds:['editor_get_scene'],resources:[{kind:'EditorInstance',resourceId:instanceId}],permissionClass:'ReadOnly'}});
  const grant=f.authority.issueGrant(approve(f.authority,f.authority.requestGrant(actor.principal.principalId,request)).approvalId),binding={principalId:actor.principal.principalId,connectionNonce:nonce()};
  const call=invocation(request,grant.grantId,{parameters}),permit=f.authority.issueInvocationPermit(binding,call),snapshot=f.authority.snapshot(binding.connectionNonce,nonce());
  const target:VerificationTarget={schemaVersion:2,issuerId:f.state.issuerId,hostEpoch:f.authority.hostEpoch,principalId:actor.principal.principalId,taskId:grant.taskId,grantId:grant.grantId,toolId:call.toolId,resource:call.resource,projectId:call.projectId,workspaceId:null,editorInstanceId:instanceId,sessionGeneration:1,connectionNonce:binding.connectionNonce,operationId:call.operationId,idempotencyKey:call.idempotencyKey};
  return {...f,actor,grant,binding,request,call,permit,snapshot,input:{command:'dispatch',sceneReads:true,trust:f.trust,identity:{instanceId,sessionGeneration:1,projectId:request.scope.projectId,workspaceId:null},delivery:{deliveryId:randomUUID(),deadline:new Date(Date.now()+5000).toISOString(),target,grant,permit,parameters},snapshot}};
}
test('TS-issued authorization gates the C++ scene source after queued revocation and cancellation',async t=>{
  for(const scenario of ['allowed','revoke','principal','rotate','cancel','disconnect','stop','replay'])await t.test(scenario,()=>{
    const f=setup();try{
      const input:any=f.input;
      if(scenario==='revoke')f.authority.revokeGrant(f.grant.grantId,1);
      if(scenario==='principal')f.authority.changePrincipal(f.actor.principal.principalId,1,'Revoked');
      if(scenario==='rotate')f.authority.rotateSigningKey();
      if(['revoke','principal','rotate'].includes(scenario))input.finalSnapshot=f.authority.snapshot(f.binding.connectionNonce,nonce());
      if(['cancel','disconnect','stop','replay'].includes(scenario))input[scenario]=true;
      const result=cpp(input);assert.equal(result.ok,true);assert.equal(result.effects,0);
      assert.equal(result.sceneReads,['allowed','replay'].includes(scenario)?1:0);
      if(scenario==='allowed'){assert.equal(result.completions[0].outcome.ok,true);assert.equal(result.completions[0].outcome.result.source,'EditorMainThread');}
      if(scenario==='replay')assert.equal(result.replay,'ReplayDetected');
    }finally{f.close();}
  });
});
test('signed parameters cannot inject approval or arbitrary property access into native scene reads',()=>{
  for(const parameters of [{approved:true},{propertyPath:'../../credentials'},{principalId:'forged'}]){
    const f=setup(parameters);try{assert.deepEqual(cpp(f.input),{ok:false,code:'InvalidSchema'});}finally{f.close();}
  }
});
test('scene query permissions require exact resources and never authorize execution tools',()=>{
  const f=authorityFixture();try{
    const actor=enroll(f.authority),instanceId=randomUUID(),sceneId=randomUUID();
    const request=grantRequest({scope:{projectId:'scene-auth',workspaceId:null,editorInstanceId:instanceId,sessionGeneration:1,
      toolIds:['editor_get_scene_hierarchy','editor_get_selection','editor_get_object'],resources:[{kind:'Scene',resourceId:sceneId}],permissionClass:'ReadOnly'}});
    const grant=f.authority.issueGrant(approve(f.authority,f.authority.requestGrant(actor.principal.principalId,request)).approvalId),binding={principalId:actor.principal.principalId,connectionNonce:nonce()};
    assert.doesNotThrow(()=>f.authority.issueInvocationPermit(binding,invocation(request,grant.grantId)));
    for(const change of [{resource:{kind:'Scene' as const,resourceId:randomUUID()}},{toolId:'shell'},{toolId:'editor_get_status'},
      {projectId:'other'},{editorInstanceId:randomUUID()},{sessionGeneration:2}])
      assert.throws(()=>f.authority.issueInvocationPermit(binding,invocation(request,grant.grantId,change)),failure('ScopeMismatch'));
    assert.throws(()=>f.authority.requestGrant(actor.principal.principalId,{...request,scope:{...request.scope,resources:[{kind:'Scene',resourceId:'*'}]}}),failure('ScopeMismatch'));
    f.authority.revokeGrant(grant.grantId,1);
    assert.throws(()=>f.authority.issueInvocationPermit(binding,invocation(request,grant.grantId)),failure('GrantUnavailable'));
  }finally{f.close();}
});
