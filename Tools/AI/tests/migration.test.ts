import {test} from 'node:test';
import assert from 'node:assert/strict';
import {DatabaseSync} from 'node:sqlite';
import {join} from 'node:path';
import {performance} from 'node:perf_hooks';
import {randomUUID} from 'node:crypto';
import {hashJson} from '../src/json.js';
import {ControlDatabase} from '../src/database.js';
import {OperationStore} from '../src/operation-store.js';
import {BOOTSTRAP_READER} from '../src/version.js';
import {temporary,record,failure} from './helpers.js';
import {authorityFixture,enroll,approve,grantRequest} from './auth-helpers.js';

function createV1(path:string):void{
  const db=new DatabaseSync(path);db.exec(`CREATE TABLE operations(id TEXT PRIMARY KEY,principal_id TEXT NOT NULL,task_id TEXT NOT NULL,idempotency_key TEXT NOT NULL,request_hash TEXT NOT NULL,document TEXT NOT NULL,UNIQUE(principal_id,task_id,idempotency_key));CREATE TABLE receipts(operation_id TEXT NOT NULL REFERENCES operations(id),revision INTEGER NOT NULL,document TEXT NOT NULL,PRIMARY KEY(operation_id,revision));PRAGMA user_version=1;`);db.close();
}
test('SQLite v1 through v3 migration preserves ledger data and is idempotent',()=>{
  const dir=temporary(),path=join(dir.root,'operations.sqlite');createV1(path);
  const oldRequest=record(),now=new Date().toISOString();
  const legacy={...oldRequest,operationId:randomUUID(),ownerPrincipalId:BOOTSTRAP_READER,parametersHash:hashJson(oldRequest.parameters),state:'Queued',revision:1,createdAt:now,updatedAt:now,result:null,error:null};
  const legacyDb=new DatabaseSync(path);legacyDb.prepare('INSERT INTO operations VALUES(?,?,?,?,?,?)').run(legacy.operationId,BOOTSTRAP_READER,oldRequest.taskId,oldRequest.idempotencyKey,hashJson(oldRequest),JSON.stringify(legacy));legacyDb.close();
  let store=new OperationStore(dir.root);
  try{
    assert.deepEqual(store.get(BOOTSTRAP_READER,legacy.operationId),legacy);
    const op=store.submitRecord(BOOTSTRAP_READER,record()).operation;store.close();store=new OperationStore(dir.root);assert.deepEqual(store.get(BOOTSTRAP_READER,op.operationId),op);store.close();
    const db=new ControlDatabase(dir.root);assert.equal(db.sql.prepare('PRAGMA user_version').get()?.user_version,3);assert.equal(db.sql.prepare('SELECT count(*) AS n FROM receipts').get()?.n,1);assert.equal(db.sql.prepare('SELECT count(*) AS n FROM editor_pairings').get()?.n,0);db.close();
  }finally{store.close();dir.cleanup();}
});
test('failed migration rolls back all auth DDL and leaves prior schema version intact',()=>{
  const dir=temporary(),path=join(dir.root,'operations.sqlite');
  try{
    createV1(path);const db=new DatabaseSync(path);db.exec('CREATE TABLE principals(collision TEXT)');db.close();
    assert.throws(()=>new ControlDatabase(dir.root),failure('StorageIncompatible'));
    const check=new DatabaseSync(path);assert.equal(check.prepare('PRAGMA user_version').get()?.user_version,1);assert.equal(check.prepare("SELECT count(*) AS n FROM sqlite_master WHERE name='authority_meta'").get()?.n,0);check.close();
  }finally{dir.cleanup();}
});
test('synchronous SQLite bounded ledger and authorization latency measured on 128 operations',t=>{
  const f=authorityFixture(),store=new OperationStore(f.db),times:number[]=[];
  try{
    const actor=enroll(f.authority),request=grantRequest(),grant=f.authority.issueGrant(approve(f.authority,f.authority.requestGrant(actor.principal.principalId,request)).approvalId);
    const start=performance.now();
    for(let i=0;i<128;i++){const at=performance.now();const op=store.submitRecord(actor.principal.principalId,record({idempotencyKey:randomUUID()})).operation;store.get(actor.principal.principalId,op.operationId);f.authority.verifyGrant(grant.grantId,actor.principal.principalId);times.push(performance.now()-at);}
    times.sort((a,b)=>a-b);const p95=times[Math.floor(times.length*.95)]!;
    t.diagnostic(JSON.stringify({count:128,totalMs:Math.round(performance.now()-start),p95Ms:Number(p95.toFixed(3)),sqliteVersion:f.db.sql.prepare('SELECT sqlite_version() AS v').get()?.v}));
    assert.ok(p95<500,'Single-host metadata path exceeded the generous regression bound; investigate before scaling.');
  }finally{store.close();f.close();}
});
