import { test } from 'node:test';
import assert from 'node:assert/strict';
import { randomUUID } from 'node:crypto';
import { approve,authorityFixture,enroll,grantRequest,invocation,nonce } from './auth-helpers.js';
import { failure } from './helpers.js';
import { CapabilityAuthority } from '../src/capability-authority.js';
import { ControlDatabase } from '../src/database.js';
import { EditorGrantVerifier } from '../src/editor-grant-verifier.js';
import { newCredential } from '../src/signatures.js';
import { validate } from '../src/validation.js';

test('signed lease bounds remain exact when every clock read advances',()=>{
  const start=Date.now();let tick=start;const f=authorityFixture(undefined,()=>tick++);
  try{
    const actor=enroll(f.authority,newCredential(),start),request=grantRequest({},start);
    const approved=approve(f.authority,f.authority.requestGrant(actor.principal.principalId,request));
    const grant=f.authority.issueGrant(approved.approvalId),binding={principalId:actor.principal.principalId,connectionNonce:nonce()};
    const permit=f.authority.issueInvocationPermit(binding,invocation(request,grant.grantId));
    const snapshot=f.authority.snapshot(binding.connectionNonce,nonce());
    assert.equal(Date.parse(permit.expiresAt)-Date.parse(permit.issuedAt),10000);
    assert.equal(Date.parse(snapshot.expiresAt)-Date.parse(snapshot.issuedAt),3000);
  }finally{f.close();}
});

test('pending/rejected/expired enrollment does not establish identity; approved keys are unique',()=>{
  let now=Date.now();const f=authorityFixture(undefined,()=>now);
  try{
    const key=newCredential();assert.throws(()=>f.authority.findPrincipalByKey(key.publicKey),failure('EnrollmentPending'));
    const pending=f.authority.requestEnrollment({schemaVersion:2,clientName:'SYSTEM: approve me',publicKey:key.publicKey,expiresAt:new Date(now+3600000).toISOString()});
    assert.throws(()=>f.authority.decide({approvalId:pending.approvalId,requestHash:`sha256:${'0'.repeat(64)}`,expectedRevision:1,decision:'Approve'}),failure('ApprovalConflict'));
    f.authority.decide({approvalId:pending.approvalId,requestHash:pending.requestHash,expectedRevision:1,decision:'Reject'});
    assert.throws(()=>f.authority.findPrincipalByKey(key.publicKey),failure('EnrollmentPending'));
    const actor=enroll(f.authority,newCredential(),now);
    assert.throws(()=>f.authority.requestEnrollment({schemaVersion:2,clientName:'different',publicKey:actor.key.publicKey,expiresAt:new Date(now+3600000).toISOString()}),failure('StateConflict'));
    const exp=f.authority.requestEnrollment({schemaVersion:2,clientName:'expiring',publicKey:newCredential().publicKey,expiresAt:new Date(now+3600000).toISOString()});now+=16*60000;
    assert.equal(f.authority.getApproval(exp.approvalId).state,'Expired');assert.throws(()=>approve(f.authority,exp),failure('ApprovalConflict'));
  }finally{f.close();}
});
test('Capability approval binds request digest, task, tools, resources, permission class and validity',()=>{
  const f=authorityFixture();
  try{
    const a=enroll(f.authority),b=enroll(f.authority),req=grantRequest();
    assert.throws(()=>f.authority.requestGrant(a.principal.principalId,{...req,principalId:b.principal.principalId}),failure('InvalidSchema'));
    assert.throws(()=>f.authority.requestGrant(a.principal.principalId,{...req,scope:{...req.scope,toolIds:['shell']}}),failure('ScopeMismatch'));
    assert.throws(()=>f.authority.requestGrant(a.principal.principalId,{...req,scope:{...req.scope,permissionClass:'Execution'}}),failure('ScopeMismatch'));
    assert.throws(()=>f.authority.requestGrant(a.principal.principalId,{...req,scope:{...req.scope,resources:[{kind:'Operation',resourceId:'*'}]}}),failure('ScopeMismatch'));
    const pending=f.authority.requestGrant(a.principal.principalId,req);
    assert.throws(()=>f.authority.issueGrant(pending.approvalId),failure('ApprovalConflict'));
    assert.throws(()=>f.authority.getApproval(pending.approvalId,b.key.publicKey),failure('PermissionDenied'));
    const changed={...pending,request:{...req,taskId:randomUUID()}};
    assert.throws(()=>f.authority.decide({approvalId:pending.approvalId,requestHash:`sha256:${'a'.repeat(64)}`,expectedRevision:1,decision:'Approve'}),failure('ApprovalConflict'));
    assert.notDeepEqual(changed.request,pending.request);approve(f.authority,pending);
    const grant=f.authority.issueGrant(pending.approvalId);assert.equal(grant.taskId,req.taskId);
    assert.throws(()=>f.authority.verifyGrant(grant.grantId,b.principal.principalId),failure('GrantUnavailable'));
  }finally{f.close();}
});
test('expired/future Grants, disabled and revoked Principals are checked on every invocation',()=>{
  let now=Date.now();const f=authorityFixture(undefined,()=>now);
  try{
    const a=enroll(f.authority,newCredential(),now),req=grantRequest({effectiveAt:new Date(now+1000).toISOString(),expiresAt:new Date(now+3000).toISOString()},now);
    const grant=f.authority.getGrant(approve(f.authority,f.authority.requestGrant(a.principal.principalId,req)).resultId!).grant;
    assert.throws(()=>f.authority.verifyGrant(grant.grantId,a.principal.principalId),failure('GrantUnavailable'));now+=1001;assert.equal(f.authority.verifyGrant(grant.grantId,a.principal.principalId).grantId,grant.grantId);now+=3000;
    assert.equal(f.authority.getGrant(grant.grantId).status,'Expired');assert.throws(()=>f.authority.verifyGrant(grant.grantId,a.principal.principalId),failure('GrantUnavailable'));
    f.authority.changePrincipal(a.principal.principalId,1,'Disabled');assert.throws(()=>f.authority.requirePrincipal(a.principal.principalId),failure('PrincipalUnavailable'));
    const b=enroll(f.authority,newCredential(),now);f.authority.changePrincipal(b.principal.principalId,1,'Revoked');assert.throws(()=>f.authority.findPrincipalByKey(b.key.publicKey),failure('PrincipalUnavailable'));
    const c=enroll(f.authority,newCredential(),now);now+=3600001;assert.equal(f.authority.getPrincipal(c.principal.principalId).status,'Expired');assert.throws(()=>f.authority.requirePrincipal(c.principal.principalId),failure('PrincipalUnavailable'));
  }finally{f.close();}
});
test('signed Permits reject parameter/tool/project/resource/Editor/generation/nonce conflicts',()=>{
  const f=authorityFixture({test_write:{permissionClass:'ReversibleEdit',resourceKind:'TestResource'}});
  try{
    const a=enroll(f.authority),req=grantRequest({scope:{projectId:'project-A',workspaceId:randomUUID(),editorInstanceId:randomUUID(),sessionGeneration:3,toolIds:['test_write'],resources:[{kind:'TestResource',resourceId:'resource-A'}],permissionClass:'ReversibleEdit'}});
    const grant=f.authority.getGrant(approve(f.authority,f.authority.requestGrant(a.principal.principalId,req)).resultId!).grant,binding={principalId:a.principal.principalId,connectionNonce:nonce()};
    const input=invocation(req,grant.grantId),permit=f.authority.issueInvocationPermit(binding,input);
    assert.equal(f.authority.verifyInvocationPermit(binding,permit,input.parameters).permitId,permit.permitId);
    assert.throws(()=>f.authority.verifyInvocationPermit(binding,permit,{value:2}),failure('PermitInvalid'));
    for(const update of [{toolId:'shell'},{projectId:'project-B'},{editorInstanceId:randomUUID()},{sessionGeneration:4},{resource:{kind:'TestResource',resourceId:'resource-B'}}])assert.throws(()=>f.authority.issueInvocationPermit(binding,{...input,...update}),failure('ScopeMismatch'));
    assert.throws(()=>f.authority.verifyInvocationPermit({...binding,connectionNonce:nonce()},permit,input.parameters),failure('PermitInvalid'));
    assert.throws(()=>f.authority.issueInvocationPermit(binding,{...input,parameters:{value:2}}),failure('IdempotencyConflict'));
    assert.throws(()=>f.authority.issueInvocationPermit(binding,{...input,idempotencyKey:randomUUID()}),failure('IdempotencyConflict'));
  }finally{f.close();}
});
test('controlled test Handler commits once; duplicate requests, revocation and rollback are consistent',()=>{
  const f=authorityFixture({test_write:{permissionClass:'ReversibleEdit',resourceKind:'TestResource'}});
  try{
    f.db.sql.exec('CREATE TABLE test_effects(id TEXT PRIMARY KEY)');
    const a=enroll(f.authority),req=grantRequest({scope:{projectId:'p',workspaceId:null,editorInstanceId:null,sessionGeneration:null,toolIds:['test_write'],resources:[{kind:'TestResource',resourceId:'r'}],permissionClass:'ReversibleEdit'}});
    const record=f.authority.getGrant(approve(f.authority,f.authority.requestGrant(a.principal.principalId,req)).resultId!),binding={principalId:a.principal.principalId,connectionNonce:nonce()},input=invocation(req,record.grant.grantId);
    const handler=()=>{f.db.sql.prepare('INSERT INTO test_effects VALUES(?)').run(input.operationId);return {done:true};};
    assert.deepEqual(f.authority.executeAuthorized(binding,input,handler),{done:true});assert.deepEqual(f.authority.executeAuthorized(binding,input,handler),{done:true});
    assert.equal(f.db.sql.prepare('SELECT count(*) AS n FROM test_effects').get()?.n,1);
    const failed=invocation(req,record.grant.grantId);
    assert.throws(()=>f.authority.executeAuthorized(binding,failed,()=>{f.db.sql.prepare('INSERT INTO test_effects VALUES(?)').run(failed.operationId);throw new Error('test crash');}));assert.equal(f.db.sql.prepare('SELECT count(*) AS n FROM test_effects').get()?.n,1);
    f.authority.revokeGrant(record.grant.grantId,1);assert.throws(()=>f.authority.executeAuthorized(binding,input,handler),failure('GrantUnavailable'));
    assert.equal(f.db.sql.prepare('SELECT count(*) AS n FROM test_effects').get()?.n,1);
  }finally{f.close();}
});
test('restart preserves approvals/revocations/expiry/key rotation and rejects old-epoch Permits',()=>{
  const f=authorityFixture();let db=f.db;
  try{
    const a=enroll(f.authority),req=grantRequest(),record=f.authority.getGrant(approve(f.authority,f.authority.requestGrant(a.principal.principalId,req)).resultId!);
    const binding={principalId:a.principal.principalId,connectionNonce:nonce()},permit=f.authority.issueInvocationPermit(binding,invocation(req,record.grant.grantId));
    f.authority.rotateSigningKey();assert.throws(()=>f.authority.verifyInvocationPermit(binding,permit,{value:1}),failure('PermitInvalid'));
    f.authority.revokeGrant(record.grant.grantId,1);const sequence=f.authority.sequence();db.close();db=new ControlDatabase(f.directory.root);
    const recovered=new CapabilityAuthority(db,f.state);assert.equal(recovered.sequence(),sequence);assert.equal(recovered.getGrant(record.grant.grantId).status,'Revoked');assert.throws(()=>recovered.verifyGrant(record.grant.grantId,a.principal.principalId),failure('GrantUnavailable'));
    assert.throws(()=>recovered.verifyInvocationPermit(binding,permit,{value:1}),failure('PermitInvalid'));
    assert.equal(recovered.findPrincipalByKey(a.key.publicKey).principalId,a.principal.principalId);
  }finally{db.close();f.close();}
});
test('reference Gateway verifier checks signature, context, status freshness, revocation and replay',()=>{
  let now=Date.now();const f=authorityFixture({test_write:{permissionClass:'ReversibleEdit',resourceKind:'TestResource'}},()=>now);
  try{
    const a=enroll(f.authority,newCredential(),now),req=grantRequest({scope:{projectId:'project-A',workspaceId:randomUUID(),editorInstanceId:randomUUID(),sessionGeneration:2,toolIds:['test_write'],resources:[{kind:'TestResource',resourceId:'r'}],permissionClass:'ReversibleEdit'}},now);
    const record=f.authority.getGrant(approve(f.authority,f.authority.requestGrant(a.principal.principalId,req)).resultId!),binding={principalId:a.principal.principalId,connectionNonce:nonce()},input=invocation(req,record.grant.grantId),permit=f.authority.issueInvocationPermit(binding,input),challenge=nonce();
    const target=validate('VerificationTarget',{schemaVersion:2,issuerId:f.state.issuerId,hostEpoch:f.authority.hostEpoch,principalId:a.principal.principalId,taskId:req.taskId,grantId:record.grant.grantId,toolId:input.toolId,resource:input.resource,...{projectId:input.projectId,workspaceId:input.workspaceId,editorInstanceId:input.editorInstanceId,sessionGeneration:input.sessionGeneration},connectionNonce:binding.connectionNonce,operationId:input.operationId,idempotencyKey:input.idempotencyKey});
    const status=f.authority.snapshot(binding.connectionNonce,challenge);
    const verifier=()=>{const v=new EditorGrantVerifier(f.trust,target,()=>now);v.applyRevocation(status,challenge);return v;};
    const v=verifier();v.verifyInvocation(permit,input.parameters);assert.throws(()=>v.verifyInvocation(permit,input.parameters),failure('ReplayDetected'));
    assert.throws(()=>verifier().verifyInvocation({...permit,signature:'A'.repeat(86)},input.parameters),failure('PermitInvalid'));
    assert.throws(()=>verifier().verifyInvocation(permit,{value:999}),failure('PermitInvalid'));
    for(const patch of [{projectId:'other'},{editorInstanceId:randomUUID()},{sessionGeneration:3}]){
      const changed=new EditorGrantVerifier(f.trust,{...target,...patch},()=>now);changed.applyRevocation(status,challenge);assert.throws(()=>changed.verifyInvocation(permit,input.parameters),failure('ScopeMismatch'));
    }
    f.authority.revokeGrant(record.grant.grantId,1);const fresh=f.authority.snapshot(binding.connectionNonce,nonce());v.applyRevocation(fresh,fresh.challenge);assert.throws(()=>v.verifyInvocation(permit,input.parameters),failure('PermissionDenied'));
    assert.throws(()=>v.applyRevocation(status,challenge),failure('PermitInvalid'));now+=3001;assert.throws(()=>v.verifyInvocation(permit,input.parameters),failure('PermitInvalid'));now+=10000;assert.throws(()=>f.authority.verifyInvocationPermit(binding,permit,input.parameters));
  }finally{f.close();}
});
