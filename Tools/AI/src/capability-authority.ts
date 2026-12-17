import { randomUUID } from 'node:crypto';
import type { ApprovalDecision, ApprovalRecord, CapabilityGrant, ClientCredential, GrantRecord, InvocationPermit, InvocationRequest, JsonValue, Principal, RevocationSnapshot } from './contracts.generated.js';
import { ControlDatabase } from './database.js';
import type { AuthorityState } from './authority-state.js';
import { ControlFailure } from './errors.js';
import { canonicalJson, hashJson } from './json.js';
import { newCredential, signValue, unsigned, verifyValue } from './signatures.js';
import { validate } from './validation.js';

import {EDITOR_TOOLS} from './editor-tools.js';

type Row = {document:string};
export interface ToolPolicy { permissionClass: CapabilityGrant['scope']['permissionClass']; resourceKind: InvocationRequest['resource']['kind']; }
export const PUBLIC_TOOL_POLICIES: Readonly<Record<string,ToolPolicy>> = Object.freeze({operations_get:{permissionClass:'ReadOnly',resourceKind:'Operation'},editor_get_instances:{permissionClass:'ReadOnly',resourceKind:'EditorProject'},...Object.fromEntries(Object.entries(EDITOR_TOOLS).map(([id,tool])=>[id,{permissionClass:'ReadOnly' as const,resourceKind:tool.resourceKind}]))});
export interface InvocationBinding { principalId:string; connectionNonce:string; }

/** Shared SQLite transaction authority. All network entrypoints derive actor
 * identity from authenticated connections; none accept a caller-owned Principal.
 */
export class CapabilityAuthority {
  readonly hostEpoch = randomUUID();
  constructor(readonly database: ControlDatabase, readonly state: AuthorityState, private readonly tools: Readonly<Record<string,ToolPolicy>>=PUBLIC_TOOL_POLICIES, private readonly clock:()=>number=Date.now) {
    database.transaction(() => {
      const pinned=this.meta('issuerId');
      if (pinned && pinned!==state.issuerId) throw new ControlFailure('HostIdentityMismatch','Database belongs to a different authority.');
      this.setMeta('issuerId',state.issuerId); this.setMeta('rootPublicKey',this.matchRoot());
      if (!database.sql.prepare('SELECT id FROM signing_keys WHERE active=1').get()) this.insertSigningKey();
    });
  }
  private matchRoot():string {
    const existing=this.meta('rootPublicKey');
    if (existing && existing!==this.state.rootKey.publicKey) throw new ControlFailure('HostIdentityMismatch','Authority key does not match the database.');
    return this.state.rootKey.publicKey;
  }
  private now():string { return new Date(this.clock()).toISOString(); }
  private meta(key:string):string|undefined { return (this.database.sql.prepare('SELECT value FROM authority_meta WHERE key=?').get(key) as {value:string}|undefined)?.value; }
  private setMeta(key:string,value:string):void { this.database.sql.prepare('INSERT INTO authority_meta VALUES (?,?) ON CONFLICT(key) DO UPDATE SET value=excluded.value').run(key,value); }
  sequence():number { return Number(this.meta('sequence')); }
  policyRevision():number { return Number(this.meta('policyRevision')); }
  private bump():void { this.setMeta('sequence',String(this.sequence()+1)); }
  private audit(event:string,id:string):void { this.database.sql.prepare('INSERT INTO auth_audit(event,subject_id,at) VALUES(?,?,?)').run(event,id,this.now()); }
  private durableExpiry(body:()=>void):void { if(this.database.transactionActive)body();else this.database.transaction(body); }
  private insertSigningKey():{keyId:string;publicKey:string} {
    const key=newCredential(), id=randomUUID();
    this.database.sql.prepare('INSERT INTO signing_keys VALUES (?,?,?,1)').run(id,key.publicKey,key.privateKey);
    return {keyId:id,publicKey:key.publicKey};
  }
  activeKey():{keyId:string;publicKey:string} {
    const row=this.database.sql.prepare('SELECT id,public_key FROM signing_keys WHERE active=1').get() as {id:string;public_key:string};
    return {keyId:row.id,publicKey:row.public_key};
  }
  rotateSigningKey():{schemaVersion:2;keyId:string;publicKey:string;sequence:number} {
    return this.database.transaction(() => {
      this.database.sql.prepare("UPDATE signing_keys SET active=0,private_key='' WHERE active=1").run();
      const key=this.insertSigningKey(); this.bump(); this.audit('SigningKeyRotated',key.keyId);
      return {schemaVersion:2,...key,sequence:this.sequence()};
    });
  }
  requestEnrollment(input:unknown):ApprovalRecord {
    const spec=validate('EnrollmentSpec',input);
    this.future(spec.expiresAt,7*86400000);
    if (this.database.sql.prepare('SELECT id FROM principals WHERE public_key=?').get(spec.publicKey)) throw new ControlFailure('StateConflict','This client key already has a Principal.');
    return this.requestApproval(spec.publicKey,null,'Enrollment',spec);
  }
  private future(time:string,max=86400000):void {
    validate('Timestamp',time); if (Date.parse(time)<=this.clock() || Date.parse(time)>this.clock()+max) throw new ControlFailure('InvalidSchema','Invalid requested validity window.');
  }
  private requestApproval(ownerKey:string,principalId:string|null,kind:ApprovalRecord['kind'],request:ApprovalRecord['request']):ApprovalRecord {
    return this.database.transaction(() => {
      const requestHash=hashJson({kind,principalId,request});
      const existing=this.database.sql.prepare('SELECT document FROM approvals WHERE owner_key=? AND request_hash=?').get(ownerKey,requestHash) as Row|undefined;
      if (existing) return this.expireApproval(validate('ApprovalRecord',JSON.parse(existing.document)));
      if (Number((this.database.sql.prepare("SELECT count(*) AS n FROM approvals WHERE json_extract(document,'$.state')='Pending' AND json_extract(document,'$.expiresAt')>?").get(this.now()) as {n:number}).n)>=256) throw new ControlFailure('HostBusy','Approval queue is full.',true);
      const record=validate('ApprovalRecord',{schemaVersion:2,approvalId:randomUUID(),principalId,kind,requestHash,request,state:'Pending',createdAt:this.now(),expiresAt:new Date(Math.min(this.clock()+15*60000,Date.parse(request.expiresAt))).toISOString(),revision:1,resultId:null});
      this.database.sql.prepare('INSERT INTO approvals VALUES(?,?,?,?)').run(record.approvalId,ownerKey,requestHash,JSON.stringify(record));
      this.audit('ApprovalRequested',record.approvalId); return record;
    });
  }
  private expireApproval(record:ApprovalRecord):ApprovalRecord {
    if (record.state==='Pending' && Date.parse(record.expiresAt)<=this.clock()) {
      const next:ApprovalRecord={...record,state:'Expired',revision:record.revision+1};
      this.durableExpiry(()=>{this.database.sql.prepare('UPDATE approvals SET document=? WHERE id=?').run(JSON.stringify(next),record.approvalId);this.audit('ApprovalExpired',record.approvalId);});return next;
    }
    return record;
  }
  getApproval(id:string,ownerKey?:string):ApprovalRecord {
    validate('Id',id);
    const row=this.database.sql.prepare(ownerKey?'SELECT document FROM approvals WHERE id=? AND owner_key=?':'SELECT document FROM approvals WHERE id=?').get(...(ownerKey?[id,ownerKey]:[id])) as Row|undefined;
    if (!row) throw new ControlFailure('PermissionDenied','Approval is unavailable to this client.');
    return this.expireApproval(validate('ApprovalRecord',JSON.parse(row.document)));
  }
  listApprovals():ApprovalRecord[] { return (this.database.sql.prepare('SELECT document FROM approvals ORDER BY rowid DESC LIMIT 64').all() as Row[]).map(row=>this.expireApproval(validate('ApprovalRecord',JSON.parse(row.document)))); }
  findPrincipalByKey(publicKey:string):Principal {
    validate('PublicKey',publicKey);
    const row=this.database.sql.prepare('SELECT document FROM principals WHERE public_key=?').get(publicKey) as Row|undefined;
    if (!row) throw new ControlFailure('EnrollmentPending','Client has no approved Principal.');
    return this.activePrincipal(this.getPrincipal(validate('Principal',JSON.parse(row.document)).principalId));
  }
  getPrincipal(id:string):Principal {
    validate('Id',id); const row=this.database.sql.prepare('SELECT document FROM principals WHERE id=?').get(id) as Row|undefined;
    if (!row) throw new ControlFailure('PrincipalUnavailable','Principal is unavailable.');
    const principal=validate('Principal',JSON.parse(row.document));
    if(principal.status==='Active' && Date.parse(principal.expiresAt)<=this.clock()){
      const next:Principal={...principal,status:'Expired',revision:principal.revision+1};
      this.durableExpiry(()=>{this.database.sql.prepare('UPDATE principals SET document=? WHERE id=?').run(JSON.stringify(next),id);this.bump();this.audit('PrincipalExpired',id);});return next;
    }return principal;
  }
  requirePrincipal(id:string):Principal { return this.activePrincipal(this.getPrincipal(id)); }
  private activePrincipal(principal:Principal):Principal {
    if (principal.status!=='Active' || Date.parse(principal.expiresAt)<=this.clock()) throw new ControlFailure('PrincipalUnavailable','Principal is expired, disabled or revoked.');
    return principal;
  }
  requestGrant(principalId:string,input:unknown):ApprovalRecord {
    const principal=this.requirePrincipal(principalId), request=validate('GrantRequest',input);
    this.checkScope(request.scope); this.future(request.expiresAt);
    if (Date.parse(request.expiresAt)>Date.parse(principal.expiresAt) || Date.parse(request.effectiveAt)>=Date.parse(request.expiresAt)) throw new ControlFailure('InvalidSchema','Grant window must be contained in Principal validity.');
    return this.requestApproval(principal.publicKey,principalId,'Capability',request);
  }
  private checkScope(scope:CapabilityGrant['scope']):void {
    if (!scope.toolIds.length || !scope.resources.length || (scope.editorInstanceId===null)!==(scope.sessionGeneration===null)) throw new ControlFailure('ScopeMismatch','An explicit tool/resource scope and coherent Editor binding are required.');
    for (const id of scope.toolIds) {
      const policy=this.tools[id];
      if (!policy || policy.permissionClass!==scope.permissionClass || scope.resources.some(resource=>resource.kind!==policy.resourceKind)) throw new ControlFailure('ScopeMismatch','Tool/resource/permission scope is not enabled by this Host.');
    }
    if (scope.resources.some(resource=>resource.resourceId==='*' || /[\\/]/.test(resource.resourceId))) throw new ControlFailure('ScopeMismatch','Resource identities must be explicit stable IDs, not paths or wildcards.');
  }
  decide(input:unknown):ApprovalRecord {
    const decision:ApprovalDecision=validate('ApprovalDecision',input);
    return this.database.transaction(() => {
      const record=this.getApproval(decision.approvalId);
      if (record.state!=='Pending' || record.revision!==decision.expectedRevision || record.requestHash!==decision.requestHash || hashJson({kind:record.kind,principalId:record.principalId,request:record.request})!==record.requestHash) throw new ControlFailure('ApprovalConflict','Approval changed, expired or already has a decision.');
      let resultId:string|null=null;
      if (decision.decision==='Approve') {
        if (record.kind==='Enrollment') {
          if(Number((this.database.sql.prepare('SELECT count(*) AS n FROM principals').get() as {n:number}).n)>=256)throw new ControlFailure('HostBusy','Principal capacity reached.',true);
          const spec=validate('EnrollmentSpec',record.request); this.future(spec.expiresAt,7*86400000);
          if(this.database.sql.prepare('SELECT public_key FROM editor_pairings WHERE public_key=?').get(spec.publicKey))throw new ControlFailure('ApprovalConflict','This key is reserved for an Editor pairing.');
          if(this.database.sql.prepare('SELECT id FROM principals WHERE public_key=?').get(spec.publicKey))throw new ControlFailure('ApprovalConflict','Client key was already enrolled by another approval.');
          const principal:Principal={schemaVersion:2,principalId:randomUUID(),publicKey:spec.publicKey,clientName:spec.clientName,assurance:'LocalKeyPossession',status:'Active',securityBoundaryId:null,createdAt:this.now(),expiresAt:spec.expiresAt,revision:1};
          this.database.sql.prepare('INSERT INTO principals VALUES(?,?,?)').run(principal.principalId,principal.publicKey,JSON.stringify(principal)); resultId=principal.principalId;
        } else {
          if(Number((this.database.sql.prepare('SELECT count(*) AS n FROM grants').get() as {n:number}).n)>=256)throw new ControlFailure('HostBusy','Grant capacity reached.',true);
          if (!record.principalId) throw new ControlFailure('ApprovalConflict','Capability has no Principal.');
          const principal=this.requirePrincipal(record.principalId), request=validate('GrantRequest',record.request); this.checkScope(request.scope); this.future(request.expiresAt);
          if (Date.parse(request.expiresAt)>Date.parse(principal.expiresAt)) throw new ControlFailure('ApprovalConflict','Principal validity changed.');
          const payload={schemaVersion:2 as const,grantId:randomUUID(),issuerId:this.state.issuerId,principalId:principal.principalId,taskId:request.taskId,scope:request.scope,effectiveAt:request.effectiveAt,issuedAt:this.now(),expiresAt:request.expiresAt,policyRevision:this.policyRevision(),revocationReference:randomUUID(),approvalId:record.approvalId};
          const grant=validate('CapabilityGrant',{...payload,signature:signValue(this.state.rootKey,'grant',payload)});
          const row:GrantRecord={schemaVersion:2,grant,status:'Active',revision:1};
          this.database.sql.prepare('INSERT INTO grants VALUES(?,?,?,?)').run(grant.grantId,grant.principalId,grant.taskId,JSON.stringify(row)); resultId=grant.grantId;
        }
      }
      const next:ApprovalRecord={...record,state:decision.decision==='Approve'?'Approved':'Rejected',revision:record.revision+1,resultId};
      this.database.sql.prepare('UPDATE approvals SET document=? WHERE id=?').run(JSON.stringify(next),record.approvalId);
      this.audit(next.state,record.approvalId); return next;
    });
  }
  getGrant(id:string,owner?:string):GrantRecord {
    validate('Id',id); const row=this.database.sql.prepare('SELECT document FROM grants WHERE id=?').get(id) as Row|undefined;
    if (!row) throw new ControlFailure('GrantUnavailable','Grant is unavailable.');
    const record=validate('GrantRecord',JSON.parse(row.document));
    if (owner && record.grant.principalId!==owner) throw new ControlFailure('GrantUnavailable','Grant is unavailable.');
    if(record.status==='Active' && Date.parse(record.grant.expiresAt)<=this.clock()){
      const next:GrantRecord={...record,status:'Expired',revision:record.revision+1};
      this.durableExpiry(()=>{this.database.sql.prepare('UPDATE grants SET document=? WHERE id=?').run(JSON.stringify(next),id);this.bump();this.audit('GrantExpired',id);});return next;
    }return record;
  }
  issueGrant(approvalId:string):CapabilityGrant {
    const approval=this.getApproval(approvalId);
    if(approval.kind!=='Capability'||approval.state!=='Approved'||!approval.resultId||!approval.principalId)throw new ControlFailure('ApprovalConflict','A persisted operator-approved Capability request is required.');
    return this.verifyGrant(approval.resultId,approval.principalId);
  }
  verifyGrant(id:string,owner:string):CapabilityGrant {
    this.requirePrincipal(owner); const record=this.getGrant(id,owner), grant=record.grant;
    if (record.status!=='Active' || Date.parse(grant.effectiveAt)>this.clock() || Date.parse(grant.expiresAt)<=this.clock() || grant.policyRevision!==this.policyRevision() || !verifyValue(this.state.rootKey.publicKey,'grant',unsigned(grant),grant.signature)) throw new ControlFailure('GrantUnavailable','Grant is expired, revoked, inactive or invalid.');
    return grant;
  }
  revokeGrant(id:string,expectedRevision:number):GrantRecord {
    return this.database.transaction(() => {
      const record=this.getGrant(id);
      if (record.revision!==expectedRevision) throw new ControlFailure('StateConflict','Grant revision changed.');
      if (record.status==='Revoked') return record;
      const next:GrantRecord={...record,status:'Revoked',revision:record.revision+1};
      this.database.sql.prepare('UPDATE grants SET document=? WHERE id=?').run(JSON.stringify(next),id); this.bump(); this.audit('GrantRevoked',id); return next;
    });
  }
  changePrincipal(id:string,expectedRevision:number,status:'Disabled'|'Revoked'):Principal {
    return this.database.transaction(() => {
      const principal=this.getPrincipal(id);
      if (principal.revision!==expectedRevision || principal.status==='Revoked') throw new ControlFailure('StateConflict','Principal revision/state changed.');
      const next:Principal={...principal,status,revision:principal.revision+1};
      this.database.sql.prepare('UPDATE principals SET document=? WHERE id=?').run(JSON.stringify(next),id);
      for (const row of this.database.sql.prepare('SELECT document FROM grants WHERE principal_id=?').all(id) as Row[]) {
        const grant=validate('GrantRecord',JSON.parse(row.document));
        if (grant.status==='Active') this.database.sql.prepare('UPDATE grants SET document=? WHERE id=?').run(JSON.stringify({...grant,status:'Revoked',revision:grant.revision+1}),grant.grant.grantId);
      }
      this.bump(); this.audit(status,id); return next;
    });
  }
  private authorizedRequest(binding:InvocationBinding,input:unknown):{request:InvocationRequest;grant:CapabilityGrant;digest:string} {
    const request=validate('InvocationRequest',input),grant=this.verifyGrant(request.grantId,binding.principalId), scope=grant.scope;
    const policy=this.tools[request.toolId];
    if (!policy || policy.permissionClass!==scope.permissionClass || !scope.toolIds.includes(request.toolId) || !scope.resources.some(resource=>canonicalJson(resource)===canonicalJson(request.resource)) || request.resource.kind!==policy.resourceKind || ['projectId','workspaceId','editorInstanceId','sessionGeneration'].some(key=>request[key as keyof InvocationRequest]!==scope[key as keyof typeof scope])) throw new ControlFailure('ScopeMismatch','Invocation does not match approved tools, resources or project/Editor scope.');
    const digest=hashJson({principalId:binding.principalId,taskId:grant.taskId,...request});
    return {request,grant,digest};
  }
  issueInvocationPermit(binding:InvocationBinding,input:unknown):InvocationPermit {
    validate('Nonce',binding.connectionNonce);
    return this.database.transaction(() => {
      const {request,grant,digest}=this.authorizedRequest(binding,input);
      const existing=this.database.sql.prepare('SELECT request_hash,operation_id FROM invocations WHERE principal_id=? AND task_id=? AND idempotency_key=?').get(binding.principalId,grant.taskId,request.idempotencyKey) as {request_hash:string;operation_id:string}|undefined;
      if (existing && existing.request_hash!==digest) throw new ControlFailure('IdempotencyConflict','Invocation key is already bound to different parameters or resource identity.');
      if (!existing) {
        if(Number((this.database.sql.prepare('SELECT count(*) AS n FROM invocations WHERE principal_id=?').get(binding.principalId) as {n:number}).n)>=4096)throw new ControlFailure('HostBusy','Principal invocation ledger capacity reached.',true);
        const operation=this.database.sql.prepare('SELECT idempotency_key FROM invocations WHERE principal_id=? AND operation_id=?').get(binding.principalId,request.operationId);
        if (operation) throw new ControlFailure('IdempotencyConflict','Operation identity is already bound to another invocation.');
        this.database.sql.prepare('INSERT INTO invocations VALUES(?,?,?,?,?,NULL)').run(binding.principalId,grant.taskId,request.idempotencyKey,digest,request.operationId);
      }
      const previous=this.database.sql.prepare('SELECT document FROM permits WHERE principal_id=? AND task_id=? AND idempotency_key=? ORDER BY rowid DESC LIMIT 1').get(binding.principalId,grant.taskId,request.idempotencyKey) as Row|undefined;
      const key=this.activeKey();
      if (previous) {
        const p=validate('InvocationPermit',JSON.parse(previous.document));
        if (p.hostEpoch===this.hostEpoch && p.connectionNonce===binding.connectionNonce && p.revocationSequence===this.sequence() && p.keyId===key.keyId && Date.parse(p.expiresAt)>this.clock()) return p;
      }
      this.database.sql.prepare("DELETE FROM permits WHERE json_extract(document,'$.expiresAt')<=?").run(this.now());
      if(Number((this.database.sql.prepare('SELECT count(*) AS n FROM permits').get() as {n:number}).n)>=4096)throw new ControlFailure('HostBusy','In-flight permit capacity reached.',true);
      const issuedMillis=this.clock();
      const payload={schemaVersion:2 as const,permitId:randomUUID(),issuerId:this.state.issuerId,hostEpoch:this.hostEpoch,grantId:grant.grantId,principalId:binding.principalId,taskId:grant.taskId,scope:grant.scope,resource:request.resource,toolId:request.toolId,parametersHash:hashJson(request.parameters),operationId:request.operationId,idempotencyKey:request.idempotencyKey,connectionNonce:binding.connectionNonce,issuedAt:new Date(issuedMillis).toISOString(),expiresAt:new Date(Math.min(Date.parse(grant.expiresAt),issuedMillis+10000)).toISOString(),policyRevision:this.policyRevision(),revocationSequence:this.sequence(),keyId:key.keyId};
      const signer=this.database.sql.prepare('SELECT private_key FROM signing_keys WHERE id=? AND active=1').get(key.keyId) as {private_key:string};
      const credential:ClientCredential={schemaVersion:2,publicKey:key.publicKey,privateKey:signer.private_key};
      const permit=validate('InvocationPermit',{...payload,signature:signValue(credential,'permit',payload)});
      this.database.sql.prepare('INSERT INTO permits(id,principal_id,task_id,idempotency_key,document) VALUES(?,?,?,?,?)').run(permit.permitId,binding.principalId,grant.taskId,request.idempotencyKey,JSON.stringify(permit));
      return permit;
    });
  }
  verifyInvocationPermit(binding:InvocationBinding,input:unknown,parameters:JsonValue):InvocationPermit {
    const permit=validate('InvocationPermit',input),key=this.activeKey();
    const row=this.database.sql.prepare('SELECT document FROM permits WHERE id=?').get(permit.permitId) as Row|undefined;
    if (!row || canonicalJson(JSON.parse(row.document))!==canonicalJson(permit) || permit.issuerId!==this.state.issuerId || permit.hostEpoch!==this.hostEpoch || permit.principalId!==binding.principalId || permit.connectionNonce!==binding.connectionNonce || permit.keyId!==key.keyId || permit.revocationSequence!==this.sequence() || permit.policyRevision!==this.policyRevision() || !verifyValue(key.publicKey,'permit',unsigned(permit),permit.signature)) throw new ControlFailure('PermitInvalid','Invocation permit binding/signature is invalid.');
    if (Date.parse(permit.expiresAt)<=this.clock()) throw new ControlFailure('PermitExpired','Invocation permit expired.');
    if (hashJson(parameters)!==permit.parametersHash) throw new ControlFailure('PermitInvalid','Invocation parameters changed.');
    this.verifyGrant(permit.grantId,binding.principalId); return permit;
  }
  /** Only synchronous, bounded handlers are allowed here. Durable external side
   * effects need P1-02+ reconciliation; a SQLite receipt cannot roll them back.
   */
  executeAuthorized(binding:InvocationBinding,request:InvocationRequest,handler:(permit:InvocationPermit)=>JsonValue):JsonValue {
    const permit=this.issueInvocationPermit(binding,request);
    return this.database.transaction(() => {
      this.verifyInvocationPermit(binding,permit,request.parameters);
      const row=this.database.sql.prepare('SELECT outcome FROM invocations WHERE principal_id=? AND task_id=? AND idempotency_key=?').get(binding.principalId,permit.taskId,permit.idempotencyKey) as {outcome:string|null};
      if (row.outcome!==null) return JSON.parse(row.outcome) as JsonValue;
      const used=this.database.sql.prepare('SELECT consumed FROM permits WHERE id=?').get(permit.permitId) as {consumed:number};
      if (used.consumed) throw new ControlFailure('ReplayDetected','Invocation permit has already been consumed.');
      const result=handler(permit); canonicalJson(result);
      this.database.sql.prepare('UPDATE permits SET consumed=1 WHERE id=?').run(permit.permitId);
      this.database.sql.prepare('UPDATE invocations SET outcome=? WHERE principal_id=? AND task_id=? AND idempotency_key=?').run(JSON.stringify(result),binding.principalId,permit.taskId,permit.idempotencyKey);
      return result;
    });
  }
  snapshot(connectionNonce:string,challenge:string):RevocationSnapshot {
    validate('Nonce',connectionNonce); validate('Nonce',challenge);
    const principals=(this.database.sql.prepare('SELECT id FROM principals ORDER BY id LIMIT 257').all() as {id:string}[]).map(row=>this.getPrincipal(row.id)).filter(p=>p.status!=='Active').map(p=>p.principalId);
    const grants=(this.database.sql.prepare('SELECT id FROM grants ORDER BY id LIMIT 257').all() as {id:string}[]).map(row=>this.getGrant(row.id)).filter(g=>g.status!=='Active').map(g=>g.grant.grantId);
    if (Number((this.database.sql.prepare('SELECT count(*) AS n FROM principals').get() as {n:number}).n)>256 || Number((this.database.sql.prepare('SELECT count(*) AS n FROM grants').get() as {n:number}).n)>256) throw new ControlFailure('HostBusy','Authority exceeds this release snapshot limit.');
    const issuedMillis=this.clock();
    const payload={schemaVersion:2 as const,issuerId:this.state.issuerId,hostEpoch:this.hostEpoch,connectionNonce,challenge,sequence:this.sequence(),policyRevision:this.policyRevision(),issuedAt:new Date(issuedMillis).toISOString(),expiresAt:new Date(issuedMillis+3000).toISOString(),revokedPrincipals:principals,revokedGrants:grants,activeKey:this.activeKey()};
    return validate('RevocationSnapshot',{...payload,signature:signValue(this.state.rootKey,'revocations',payload)});
  }
}
