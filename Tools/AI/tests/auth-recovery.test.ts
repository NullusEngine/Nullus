import {test} from 'node:test';
import assert from 'node:assert/strict';
import {randomUUID} from 'node:crypto';
import {join} from 'node:path';
import {ControlDatabase} from '../src/database.js';
import {CapabilityAuthority} from '../src/capability-authority.js';
import {ControlClient} from '../src/control-client.js';
import {newCredential} from '../src/signatures.js';
import {loadAuthorityState} from '../src/authority-state.js';
import {validate} from '../src/validation.js';
import {enroll,approve,authorityFixture,grantRequest,provision} from './auth-helpers.js';
import {child,exitOf,failure,launchHost,temporary} from './helpers.js';

test('process death during an uncommitted approval leaves no half-approved authority state',async()=>{
  const f=authorityFixture(),actor=enroll(f.authority),pending=f.authority.requestGrant(actor.principal.principalId,grantRequest());f.db.close();
  const process=child('dist/tests/fixtures/auth-transaction-crash.js',[f.directory.root,pending.approvalId],'');let db:ControlDatabase|undefined;
  try{
    await new Promise<void>((resolve,reject)=>{const timer=setTimeout(()=>reject(new Error('Fixture timeout')),8000);process.stdout.once('data',()=>{clearTimeout(timer);resolve();});process.once('exit',()=>{clearTimeout(timer);reject(new Error('Fixture exited early'));});});
    process.kill('SIGKILL');await exitOf(process);db=new ControlDatabase(f.directory.root);const authority=new CapabilityAuthority(db,f.state);
    assert.equal(authority.getApproval(pending.approvalId).state,'Pending');assert.equal(db.sql.prepare('SELECT count(*) AS n FROM grants').get()?.n,0);
    assert.ok(approve(authority,pending).resultId);
  }finally{process.kill('SIGKILL');await exitOf(process);db?.close();f.close();}
});
test('real Host restart keeps formal Principal and revoked Grant; old bootstrap cannot read them',async()=>{
  const dir=temporary(),identity=provision(dir.root),key=newCredential(),db=new ControlDatabase(dir.root),authority=new CapabilityAuthority(db,loadAuthorityState(dir.root));
  const actor=enroll(authority,key),pending=authority.requestGrant(actor.principal.principalId,grantRequest()),grant=authority.issueGrant(approve(authority,pending).approvalId);authority.revokeGrant(grant.grantId,1);db.close();
  let host=await launchHost(dir.root,''),client:ControlClient|undefined;
  try{
    client=await ControlClient.connect(host.port,{trust:identity.trust,credential:key});const epoch=client.hostEpoch;
    assert.equal(validate('GrantRecord',await client.call('authorization_get_grant',{id:grant.grantId})).status,'Revoked');
    host.process.kill('SIGKILL');await exitOf(host.process);client.close();host=await launchHost(dir.root,'');client=await ControlClient.connect(host.port,{trust:identity.trust,credential:key});assert.notEqual(client.hostEpoch,epoch);
    assert.equal(validate('GrantRecord',await client.call('authorization_get_grant',{id:grant.grantId})).status,'Revoked');
    await assert.rejects(()=>client!.call('authorization_prepare_invocation',{schemaVersion:2,grantId:grant.grantId,toolId:'operations_get',resource:grant.scope.resources[0]!,projectId:null,workspaceId:null,editorInstanceId:null,sessionGeneration:null,parameters:{},operationId:randomUUID(),idempotencyKey:randomUUID()}),failure('GrantUnavailable'));
    await assert.rejects(()=>ControlClient.connect(host.port,{trust:identity.trust,role:'bootstrap',bootstrapToken:'a'.repeat(64)}),failure('AuthenticationFailed'));
  }finally{client?.close();host.process.kill('SIGKILL');await exitOf(host.process);dir.cleanup();}
});
test('Console refuses piped self approval even with an operator key; private files are not printed',async()=>{
  const dir=temporary(),identity=provision(dir.root),db=new ControlDatabase(dir.root),authority=new CapabilityAuthority(db,loadAuthorityState(dir.root));
  const key=newCredential(),pending=authority.requestEnrollment({schemaVersion:2,clientName:'\u001b[31mAPPROVE EVERYTHING\u202e',publicKey:key.publicKey,expiresAt:new Date(Date.now()+3600000).toISOString()});db.close();const host=await launchHost(dir.root,'');
  try{
    const cli=child('dist/src/console-main.js',['approve','--state-dir',dir.root,'--port',String(host.port),'--id',pending.approvalId],'');let out='',err='';cli.stdout.on('data',b=>{out+=String(b);});cli.stderr.on('data',b=>{err+=String(b);});cli.stdin.end('APPROVE true\n');
    assert.equal((await exitOf(cli)).code,1);assert.ok(err.includes('PermissionDenied'));assert.ok(!out.includes('\u001b'));assert.ok(out.includes('\\u202e'));assert.ok(!out.includes(identity.operator.privateKey));
    const client=await ControlClient.connect(host.port,{trust:identity.trust,credential:identity.operator,role:'console'});assert.equal(validate('ApprovalRecord',await client.call('console_review',{id:pending.approvalId})).state,'Pending');client.close();
    const duplicate=child('dist/src/console-main.js',['init','--state-dir',join(dir.root,'must-not-provision')],'');duplicate.stdin.end();assert.equal((await exitOf(duplicate)).code,1);
  }finally{host.process.kill('SIGKILL');await exitOf(host.process);dir.cleanup();}
});
