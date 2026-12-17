import { randomBytes,randomUUID } from 'node:crypto';
import { readFileSync } from 'node:fs';
import { join } from 'node:path';
import { ControlDatabase } from '../src/database.js';
import { CapabilityAuthority,type ToolPolicy } from '../src/capability-authority.js';
import { newCredential } from '../src/signatures.js';
import { initializeAuthorityState,readHostTrust,type AuthorityState } from '../src/authority-state.js';
import { ControlClient } from '../src/control-client.js';
import { handshake } from '../src/version.js';
import { validate } from '../src/validation.js';
import type { ApprovalRecord, ClientCredential, GrantRequest, HostTrust, InvocationRequest, Principal } from '../src/contracts.generated.js';
import { temporary } from './helpers.js';

export const nonce=()=>randomBytes(32).toString('hex');
export function authorityFixture(tools?:Readonly<Record<string,ToolPolicy>>,clock?:()=>number) {
  const directory=temporary();
  const state:AuthorityState={issuerId:randomUUID(),rootKey:newCredential(),operatorPublicKey:newCredential().publicKey};
  const db=new ControlDatabase(directory.root),authority=new CapabilityAuthority(db,state,tools,clock);
  return {directory,state,db,authority,trust:{schemaVersion:2 as const,issuerId:state.issuerId,publicKey:state.rootKey.publicKey},close:()=>{db.close();directory.cleanup();}};
}
export function approve(authority:CapabilityAuthority,record:ApprovalRecord) {
  return authority.decide({approvalId:record.approvalId,requestHash:record.requestHash,expectedRevision:record.revision,decision:'Approve'});
}
export function enroll(authority:CapabilityAuthority,key=newCredential(),now=Date.now()):{key:ClientCredential;principal:Principal} {
  const record=authority.requestEnrollment({schemaVersion:2,clientName:'untrusted client label',publicKey:key.publicKey,expiresAt:new Date(now+3600000).toISOString()});
  const result=approve(authority,record);return {key,principal:authority.getPrincipal(result.resultId!)};
}
export function grantRequest(overrides:Partial<GrantRequest>={},now=Date.now()):GrantRequest {
  return {schemaVersion:2,taskId:randomUUID(),scope:{projectId:null,workspaceId:null,editorInstanceId:null,sessionGeneration:null,toolIds:['operations_get'],resources:[{kind:'Operation',resourceId:randomUUID()}],permissionClass:'ReadOnly'},effectiveAt:new Date(now-1000).toISOString(),expiresAt:new Date(now+600000).toISOString(),requestNonce:randomUUID(),...overrides};
}
export function invocation(request:GrantRequest,grantId:string,overrides:Partial<InvocationRequest>={}):InvocationRequest {
  return {schemaVersion:2,grantId,toolId:request.scope.toolIds[0]!,resource:request.scope.resources[0]!,projectId:request.scope.projectId,workspaceId:request.scope.workspaceId,editorInstanceId:request.scope.editorInstanceId,sessionGeneration:request.scope.sessionGeneration,parameters:{value:1},operationId:randomUUID(),idempotencyKey:randomUUID(),...overrides};
}
export function provision(root:string):{trust:HostTrust;operator:ClientCredential;trustPath:string} {
  initializeAuthorityState(root);return {trust:readHostTrust(join(root,'host-trust.json')),operator:validate('ClientCredential',JSON.parse(readFileSync(join(root,'operator-key.json'),'utf8'))),trustPath:join(root,'host-trust.json')};
}
export async function operatorClient(port:number,identity:{trust:HostTrust;operator:ClientCredential}):Promise<ControlClient> {
  return ControlClient.connect(port,{trust:identity.trust,credential:identity.operator,role:'console',component:handshake('control-console')});
}
export async function enrollOnline(port:number,identity:{trust:HostTrust;operator:ClientCredential},key=newCredential(),name='external-agent') {
  const pending=await ControlClient.connect(port,{trust:identity.trust,credential:key,role:'enrollment',component:handshake('enrollment-client'),clientName:name,expiresAt:new Date(Date.now()+3600000).toISOString()});
  const approval=pending.authentication!.approval!;pending.close();
  const operator=await operatorClient(port,identity);
  try{await operator.call('console_decide',{approvalId:approval.approvalId,requestHash:approval.requestHash,expectedRevision:approval.revision,decision:'Approve'});}finally{operator.close();}
  const client=await ControlClient.connect(port,{trust:identity.trust,credential:key});
  return {client,key,principal:client.authentication!.principal!};
}
export async function grantOnline(operator:ControlClient,client:ControlClient,request:GrantRequest) {
  const approval=validate('ApprovalRecord',await client.call('authorization_request',request as unknown as Record<string,import('../src/contracts.generated.js').JsonValue>));
  const decided=validate('ApprovalRecord',await operator.call('console_decide',{approvalId:approval.approvalId,requestHash:approval.requestHash,expectedRevision:approval.revision,decision:'Approve'}));
  return validate('GrantRecord',await client.call('authorization_get_grant',{id:decided.resultId!}));
}
