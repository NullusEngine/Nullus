import { test } from 'node:test';
import assert from 'node:assert/strict';
import { OperationStore } from '../src/operation-store.js';
import { BOOTSTRAP_READER } from '../src/version.js';
import { ControlClient } from '../src/control-client.js';
import { child,exitOf,failure,launchHost,record,temporary,token } from './helpers.js';
import { provision } from './auth-helpers.js';
import {readdirSync,statSync} from 'node:fs';
import {join} from 'node:path';

test('abrupt writer death preserves committed ledger records and receipts without replay',async()=>{
  const dir=temporary(),process=child('dist/tests/fixtures/crash-writer.js',[dir.root],token());let store:OperationStore|undefined;
  try{
    let text='';const ids=await new Promise<{queued:string;running:string}>((resolve,reject)=>{
      const timer=setTimeout(()=>reject(new Error('Crash writer timed out')),8000);
      process.stdout.on('data',b=>{text+=String(b);if(text.includes('\n')){clearTimeout(timer);resolve(JSON.parse(text.trim()));}});process.once('exit',()=>{clearTimeout(timer);reject(new Error('writer exited'));});
    });
    if(globalThis.process.platform!=='win32')for(const name of readdirSync(dir.root).filter(n=>n.startsWith('operations.sqlite')))assert.equal(statSync(join(dir.root,name)).mode&0o077,0,'SQLite recovery files must be private before writer death.');
    process.kill('SIGKILL');await exitOf(process);store=new OperationStore(dir.root);
    assert.equal(store.get(BOOTSTRAP_READER,ids.queued).state,'Queued');assert.equal(store.get(BOOTSTRAP_READER,ids.running).state,'NeedsReconciliation');assert.equal(store.getReceipts(BOOTSTRAP_READER,ids.running).length,3);
  }finally{process.kill('SIGKILL');await exitOf(process);store?.close();dir.cleanup();}
});
test('Host crash/restart preserves legacy records while keeping legacy access health-only',async()=>{
  const dir=temporary(),access=token(),identity=provision(dir.root);
  const seed=new OperationStore(dir.root),op=seed.submitRecord(BOOTSTRAP_READER,record()).operation;seed.close();
  let host=await launchHost(dir.root,access),client:ControlClient|undefined;
  try{
    client=await ControlClient.connect(host.port,{trust:identity.trust,role:'bootstrap',bootstrapToken:access});const epoch=client.hostEpoch;await client.call('control_health');
    host.process.kill('SIGKILL');await exitOf(host.process);client.close();host=await launchHost(dir.root,access);
    client=await ControlClient.connect(host.port,{trust:identity.trust,role:'bootstrap',bootstrapToken:access});assert.notEqual(epoch,client.hostEpoch);
    await assert.rejects(()=>client!.call('operations_get',{}),failure('PermissionDenied'));client.close();
    host.process.kill('SIGKILL');await exitOf(host.process);
    const reopened=new OperationStore(dir.root);assert.deepEqual(reopened.get(BOOTSTRAP_READER,op.operationId),op);reopened.close();assert.equal(host.stdout(),'');
  }finally{client?.close();host.process.kill('SIGKILL');await exitOf(host.process);dir.cleanup();}
});
test('second Host is refused; closed clients cannot return stale health',async()=>{
  const dir=temporary(),identity=provision(dir.root),access=token(),host=await launchHost(dir.root,access);
  try{
    const second=child('dist/src/host-main.js',['--state-dir',dir.root],access);let errors='';second.stderr.on('data',b=>{errors+=String(b);});const result=await exitOf(second);assert.notEqual(result.code,0);assert.ok(errors.includes('HostBusy'));
    const client=await ControlClient.connect(host.port,{trust:identity.trust,role:'bootstrap',bootstrapToken:access});await client.call('control_health');client.close();await assert.rejects(()=>client.call('control_health'),failure('HostUnavailable'));
  }finally{host.process.kill('SIGKILL');await exitOf(host.process);dir.cleanup();}
});
test('unprovisioned Host refuses startup instead of generating a trust root on the network path',async()=>{
  const dir=temporary(),process=child('dist/src/host-main.js',['--state-dir',dir.root],'');
  try{let errors='';process.stderr.on('data',b=>{errors+=String(b);});assert.equal((await exitOf(process)).code,1);assert.ok(errors.includes('StatePermissionsUnsafe')||errors.includes('TrustUnavailable'));assert.ok(!errors.includes('host_ready'));}
  finally{process.kill('SIGKILL');await exitOf(process);dir.cleanup();}
});
