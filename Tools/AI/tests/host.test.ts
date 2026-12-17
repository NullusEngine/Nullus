import { test } from 'node:test';
import assert from 'node:assert/strict';
import { createConnection,createServer,type Socket } from 'node:net';
import { randomUUID } from 'node:crypto';
import { ControlHost } from '../src/control-host.js';
import { ControlClient } from '../src/control-client.js';
import { readLines } from '../src/framing.js';
import { newCredential } from '../src/signatures.js';
import { handshake,PROTOCOL } from '../src/version.js';
import { MAX_MESSAGE_BYTES,validate } from '../src/validation.js';
import { enrollOnline,grantOnline,grantRequest,operatorClient,provision } from './auth-helpers.js';
import { failure,future,logCapture,record,temporary,token } from './helpers.js';
import { OperationStore } from '../src/operation-store.js';
import { ControlDatabase } from '../src/database.js';
import { CapabilityAuthority } from '../src/capability-authority.js';
import { loadAuthorityState } from '../src/authority-state.js';

function hello() {return {protocol:PROTOCOL,method:'hello',context:{requestId:randomUUID(),sessionId:randomUUID(),taskId:null,deadline:future(),idempotencyKey:null},params:{component:handshake('test-client'),clientNonce:token()}};}
async function rawCall(port:number,bytes:Buffer|string):Promise<unknown> {
  const socket=createConnection({host:'127.0.0.1',port});
  return new Promise((resolve,reject)=>{
    const timer=setTimeout(()=>{socket.destroy();reject(new Error('IPC timeout'));},5000);
    socket.once('error',error=>{clearTimeout(timer);reject(error);});
    readLines(socket,raw=>{clearTimeout(timer);socket.destroy();resolve(raw);},error=>{clearTimeout(timer);socket.destroy();reject(error);});
    socket.once('connect',()=>socket.write(bytes));
  });
}
test('real Host enrollment, distinct identities, approval, scoped Operation query, revocation and safe logs', async t=>{
  const dir=temporary(),identity=provision(dir.root),logs=logCapture();
  // Seed metadata with formal owners before starting the Host. No submission endpoint.
  const db=new ControlDatabase(dir.root),authority=new CapabilityAuthority(db,loadAuthorityState(dir.root));
  const key=newCredential(),pending=authority.requestEnrollment({schemaVersion:2,clientName:'seed-client',publicKey:key.publicKey,expiresAt:new Date(Date.now()+3600000).toISOString()});
  const approved=authority.decide({approvalId:pending.approvalId,requestHash:pending.requestHash,expectedRevision:1,decision:'Approve'});
  const store=new OperationStore(db),op=store.submitRecord(approved.resultId!,record()).operation;store.close();db.close();
  const host=new ControlHost({stateDirectory:dir.root,logger:logs.logger});const port=await host.start();
  const client=await ControlClient.connect(port,{trust:identity.trust,credential:key});
  const operator=await operatorClient(port,identity);const other=await enrollOnline(port,identity);
  let grantId='';
  try{
    await t.test('Host is Ready with no Editor, model or execution capability',async()=>{
      const health=validate('HostHealth',await client.call('control_health'));assert.equal(health.editorConnected,false);assert.equal(health.executionEnabled,false);
      assert.ok(!('startedAt'in health));assert.ok(!('serverEpoch'in health));assert.ok(!('stateDirectory'in health));
    });
    await t.test('unregistered client and spoofed Principal/Task/approval cannot authenticate or self-approve',async()=>{
      await assert.rejects(()=>ControlClient.connect(port,{trust:identity.trust,credential:newCredential()}),failure('EnrollmentPending'));
      for(const method of ['console_decide','approval_grant','development_build','shell','operations_submit','editor_scene_create'])await assert.rejects(()=>client.call(method,{approved:true,principalId:other.principal.principalId,taskId:op.taskId}),failure('PermissionDenied'));
      await assert.rejects(()=>client.call('principal_get_self',{principalId:other.principal.principalId}),failure('InvalidSchema'));
      assert.notEqual(client.authentication!.principal!.principalId,other.principal.principalId);
      assert.equal(validate('IdentityReply',await client.call('principal_get_self')).activeConnections,1);
    });
    await t.test('no Grant and different Principal cannot read private records',async()=>{
      await assert.rejects(()=>client.call('operations_get',{operationId:op.operationId,grantId:randomUUID(),invocationId:randomUUID(),idempotencyKey:randomUUID()}),failure('GrantUnavailable'));
    });
    await t.test('trusted Console approves exact digest and reads require Task/resource scope',async()=>{
      const request=grantRequest({taskId:op.taskId,scope:{projectId:null,workspaceId:null,editorInstanceId:null,sessionGeneration:null,toolIds:['operations_get'],resources:[{kind:'Operation',resourceId:op.operationId}],permissionClass:'ReadOnly'}});
      const grant=await grantOnline(operator,client,request);grantId=grant.grant.grantId;
      const query={operationId:op.operationId,grantId,invocationId:randomUUID(),idempotencyKey:randomUUID()};
      assert.deepEqual(await client.call('operations_get',query,future(),randomUUID()),op); // untrusted context.taskId cannot broaden or replace approved task
      assert.deepEqual(await client.call('operations_get',query),op);
      await assert.rejects(()=>other.client.call('operations_get',query),failure('GrantUnavailable'));
      await assert.rejects(()=>client.call('operations_get',{...query,principalId:other.principal.principalId}),failure('InvalidSchema'));
    });
    await t.test('approval races have one winner; rejected requests cannot issue a Grant',async()=>{
      const approval=validate('ApprovalRecord',await client.call('authorization_request',grantRequest() as unknown as Record<string,import('../src/contracts.generated.js').JsonValue>));
      const payload={approvalId:approval.approvalId,requestHash:approval.requestHash,expectedRevision:approval.revision,decision:'Reject'};
      const results=await Promise.allSettled([operator.call('console_decide',payload),operator.call('console_decide',{...payload,decision:'Approve'})]);
      assert.equal(results.filter(x=>x.status==='fulfilled').length,1);assert.equal(results.filter(x=>x.status==='rejected').length,1);
    });
    await t.test('concurrent Capability approval and Principal revocation cannot leave an active Grant',async()=>{
      const race=await enrollOnline(port,identity);
      try{
        const approval=validate('ApprovalRecord',await race.client.call('authorization_request',grantRequest() as unknown as Record<string,import('../src/contracts.generated.js').JsonValue>));
        const results=await Promise.allSettled([
          operator.call('console_decide',{approvalId:approval.approvalId,requestHash:approval.requestHash,expectedRevision:1,decision:'Approve'}),
          operator.call('console_change_principal',{id:race.principal.principalId,expectedRevision:1,action:'Revoke'})
        ]);
        assert.equal(results[1]!.status,'fulfilled');
        const first=results[0]!;
        if(first.status==='fulfilled'){
          const decided=validate('ApprovalRecord',first.value);assert.equal(validate('GrantRecord',await operator.call('console_grant',{id:decided.resultId!})).status,'Revoked');
        }
        await assert.rejects(()=>race.client.call('control_health'),failure('PrincipalUnavailable'));
      }finally{race.client.close();}
    });
    await t.test('revocation immediately rejects subsequent calls on an already-authenticated socket',async()=>{
      const grant=validate('GrantRecord',await operator.call('console_grant',{id:grantId}));
      await operator.call('console_revoke_grant',{id:grantId,expectedRevision:grant.revision,action:'Revoke'});
      await assert.rejects(()=>client.call('operations_get',{operationId:op.operationId,grantId,invocationId:randomUUID(),idempotencyKey:randomUUID()}),failure('GrantUnavailable'));
      const before=other.principal;
      await operator.call('console_change_principal',{id:before.principalId,expectedRevision:before.revision,action:'Disable'});
      await assert.rejects(()=>other.client.call('control_health'),failure('PrincipalUnavailable'));
    });
    await t.test('logs exclude keys, signatures, tokens and untrusted request text',()=>{
      const text=logs.messages.join('');for(const secret of [key.privateKey,identity.operator.privateKey,identity.trust.publicKey])assert.ok(!text.includes(secret));
      assert.ok(text.includes('PermissionDenied'));assert.ok(!text.includes('approved'));
    });
  }finally{client.close();other.client.close();operator.close();await host.close();dir.cleanup();}
});

test('legacy bootstrap is explicit, timed health-only; pinned Host identity and component versions are mandatory',async()=>{
  const dir=temporary(),identity=provision(dir.root),access=token(),logs=logCapture();
  const host=new ControlHost({stateDirectory:dir.root,bootstrap:{token:access,expiresAt:future()},logger:logs.logger});
  const port=await host.start();let client:ControlClient|undefined;
  try{
    client=await ControlClient.connect(port,{trust:identity.trust,role:'bootstrap',bootstrapToken:access});await client.call('control_health');
    for(const method of ['operations_get','authorization_request','console_decide','authorization_prepare_invocation','principal_get_self'])await assert.rejects(()=>client!.call(method,{}),failure('PermissionDenied'));
    await assert.rejects(()=>ControlClient.connect(port,{trust:identity.trust,role:'bootstrap',bootstrapToken:token()}),failure('AuthenticationFailed'));
    await assert.rejects(()=>ControlClient.connect(port,{trust:{...identity.trust,publicKey:newCredential().publicKey},role:'bootstrap',bootstrapToken:access}),failure('HostIdentityMismatch'));
    await assert.rejects(()=>ControlClient.connect(port,{trust:identity.trust,role:'bootstrap',bootstrapToken:access,component:{...handshake('test-client'),componentVersion:'0.1.0'}}),failure('ComponentIncompatible'));
    assert.ok(!logs.messages.join('').includes(access));
  }finally{client?.close();await host.close();dir.cleanup();}
});

test('real IPC rejects malformed, expired, oversized, wrong protocol and flooded requests',async()=>{
  const dir=temporary();provision(dir.root);const logs=logCapture(),host=new ControlHost({stateDirectory:dir.root,logger:logs.logger});const port=await host.start();
  try{
    const invalid=validate('SignedResponse',await rawCall(port,'{bad}\n'));assert.equal(invalid.body.ok,false);
    const expired=hello();expired.context.deadline=new Date(Date.now()-1).toISOString();const er=validate('SignedResponse',await rawCall(port,JSON.stringify(expired)+'\n'));assert.ok(!er.body.ok);assert.equal(er.body.error.code,'DeadlineExceeded');
    const huge=validate('SignedResponse',await rawCall(port,Buffer.alloc(MAX_MESSAGE_BYTES+1,120)));assert.ok(!huge.body.ok);assert.equal(huge.body.error.code,'RequestTooLarge');
    const old=hello();old.protocol={major:1,minor:0};const oldResult=validate('SignedResponse',await rawCall(port,JSON.stringify(old)+'\n'));assert.ok(!oldResult.body.ok);assert.equal(oldResult.body.error.code,'ProtocolIncompatible');
    const socket=createConnection({host:'127.0.0.1',port});let codes:string[]=[];
    await new Promise<void>((resolve,reject)=>{const timer=setTimeout(()=>{socket.destroy();reject(new Error('Flood socket did not close'));},5000);socket.on('error',()=>{});readLines(socket,raw=>{const s=validate('SignedResponse',raw);if(!s.body.ok)codes.push(s.body.error.code);},reject);socket.once('close',()=>{clearTimeout(timer);resolve();});socket.once('connect',()=>socket.write(Array.from({length:100},()=>JSON.stringify(hello())+'\n').join('')));});
    assert.ok(codes.includes('RateLimited'));assert.ok(logs.messages.join('').includes('RateLimited'));
  }finally{await host.close();dir.cleanup();}
});

test('port collisions return PortInUse without disturbing the existing listener',async()=>{
  const dir=temporary();provision(dir.root);const occupied=createServer((socket:Socket)=>socket.end());await new Promise<void>(resolve=>occupied.listen(0,'127.0.0.1',resolve));
  const addr=occupied.address();assert.ok(addr&&typeof addr!=='string');const host=new ControlHost({stateDirectory:dir.root,port:addr.port,logger:logCapture().logger});
  try{await assert.rejects(()=>host.start(),failure('PortInUse'));assert.equal(occupied.listening,true);}finally{await host.close();await new Promise<void>(resolve=>occupied.close(()=>resolve()));dir.cleanup();}
});
