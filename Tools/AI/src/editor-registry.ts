import {randomUUID} from 'node:crypto';
import type {Socket} from 'node:net';
import type {CapabilityAuthority,InvocationBinding} from './capability-authority.js';
import type {ControlDatabase} from './database.js';
import type {EditorIdentityV2,EditorManifest,EditorPairSpec,EditorReadiness,EditorReply,InvocationPermit,InvocationRequest,JsonValue} from './contracts.generated.js';
import {validate,assertDeadline} from './validation.js';
import {ControlFailure,publicError} from './errors.js';
import {hashJson} from './json.js';
import {attestEditorPeer,type PeerAttestor} from './peer-attestation.js';
import {CORE_EDITOR_READS,editorTool} from './editor-tools.js';

export const editorReply=(data:unknown):EditorReply=>validate('EditorReply',{schemaVersion:2,kind:'EditorReply',data});
interface LiveEditor {identity:EditorIdentityV2;manifest:EditorManifest;key:string;connection:string;online:boolean;counter:number;advanced:number;pollCounter:number;lastPoll:number|null;readiness:EditorReadiness|null;terminal:'Exited'|'Crashed'|null;}
interface Binding {connection:string;instanceId:string;generation:number;grantId:string;operationId:string;}
interface Delivery {id:string;editor:LiveEditor;actor:InvocationBinding;invocation:InvocationRequest;permit:InvocationPermit;deadline:string;bindingGrantId:string;sent:boolean;resolve:(v:EditorReply)=>void;reject:(e:unknown)=>void;timer:NodeJS.Timeout;}

/** Ephemeral live routing is deliberately separate from durable authorization.
 * No automatic Editor selection, no offline execution, no production write tool. */
export class EditorRegistry {
  private readonly editors=new Map<string,LiveEditor>();
  private readonly bindings=new Map<string,Binding>();
  private readonly deliveries=new Map<string,Delivery>();
  private readonly inflight=new Map<string,Promise<EditorReply>>();
  private readonly monitor:NodeJS.Timeout;
  constructor(private readonly db:ControlDatabase,private readonly authority:CapabilityAuthority,private readonly attest:PeerAttestor=attestEditorPeer,private readonly clock:()=>number=Date.now){
    this.monitor=setInterval(()=>{for(const e of this.editors.values())if(!e.terminal)try{process.kill(e.identity.processId,0);}catch(error){if((error as NodeJS.ErrnoException).code==='ESRCH')this.markCrashed(e.identity.instanceId);}},500).unref();
  }
  pair(input:unknown):EditorReply {
    const p=validate('EditorPairMutation',input);assertDeadline(p.spec.expiresAt);
    if(hashJson(p.spec)!==p.requestHash)throw new ControlFailure('ApprovalConflict','Pairing review hash changed.');
    if(p.spec.publicKey===this.authority.state.rootKey.publicKey||p.spec.publicKey===this.authority.state.operatorPublicKey||this.db.sql.prepare('SELECT id FROM principals WHERE public_key=?').get(p.spec.publicKey))throw new ControlFailure('PermissionDenied','Editor pairing requires an independent non-Principal, non-authority key.');
    this.db.transaction(()=>{
      if(Number((this.db.sql.prepare('SELECT count(*) n FROM editor_pairings').get() as {n:number}).n)>=64&&!this.db.sql.prepare('SELECT public_key FROM editor_pairings WHERE public_key=?').get(p.spec.publicKey))throw new ControlFailure('HostBusy','Editor pairing capacity reached.');
      this.db.sql.prepare('INSERT INTO editor_pairings VALUES(?,?,0) ON CONFLICT(public_key) DO UPDATE SET document=excluded.document,revoked=0').run(p.spec.publicKey,JSON.stringify(p.spec));
    });
    // Re-pairing never upgrades a live connection in place.
    for(const e of this.editors.values())if(e.key===p.spec.publicKey)this.disconnect(e.connection);
    return editorReply({paired:true,requestHash:p.requestHash});
  }
  hasPair(publicKey:string):boolean{return Boolean(this.db.sql.prepare('SELECT public_key FROM editor_pairings WHERE public_key=?').get(publicKey));}
  revokePair(publicKey:string):EditorReply {
    validate('PublicKey',publicKey);this.db.transaction(()=>this.db.sql.prepare('UPDATE editor_pairings SET revoked=1 WHERE public_key=?').run(publicKey));
    for(const e of this.editors.values())if(e.key===publicKey)this.disconnect(e.connection);
    return editorReply({revoked:true});
  }
  requirePair(publicKey:string):EditorPairSpec {
    const row=this.db.sql.prepare('SELECT document,revoked FROM editor_pairings WHERE public_key=?').get(publicKey) as {document:string;revoked:number}|undefined;
    if(!row||row.revoked)throw new ControlFailure('PeerUnverified','An operator-paired Editor key is required.');
    const spec=validate('EditorPairSpec',JSON.parse(row.document));
    if(Date.parse(spec.expiresAt)<=this.clock())throw new ControlFailure('PeerUnverified','Editor pairing expired.');return spec;
  }
  async register(key:string,connection:string,socket:Socket,input:unknown):Promise<EditorReply> {
    const p=validate('EditorRegistration',input),spec=this.requirePair(key),i=p.identity;
    if(i.capabilityVersion.major!==2||i.capabilityVersion.minor!==0||i.bridgeProtocolVersion.major!==2||i.bridgeProtocolVersion.minor!==0)throw new ControlFailure('ComponentIncompatible','This Host requires Editor capability 2.0 and Bridge 2.0.');
    if(i.projectId!==spec.projectId||i.workspaceId!==spec.workspaceId||i.imageHash!==spec.imageHash)throw new ControlFailure('ScopeMismatch','Editor does not match the operator-paired project/image.');
    const advertised=new Set(p.manifest.tools.map(t=>t.toolId));
    if(advertised.size!==p.manifest.tools.length || CORE_EDITOR_READS.some(id=>!advertised.has(id)))throw new ControlFailure('InvalidSchema','Bridge must report its core implemented reads exactly once.');
    await this.attest(socket,i);
    this.requirePair(key);if(socket.destroyed)throw new ControlFailure('EditorUnavailable','Editor disconnected during verification.');
    const previous=this.editors.get(i.instanceId);
    if(previous&&(previous.key!==key||previous.identity.processId!==i.processId||previous.identity.processStartedAt!==i.processStartedAt||previous.identity.processStartToken!==i.processStartToken||previous.identity.launchNonce!==i.launchNonce||previous.identity.sessionGeneration>=i.sessionGeneration))throw new ControlFailure('EditorBindingInvalid','Instance identity/generation cannot be reused.');
    if([...this.editors.values()].some(e=>e.connection===connection&&e.online))throw new ControlFailure('StateConflict','Connection already registered.');
    if(this.editors.size>=16&&!previous){const old=[...this.editors].find(([,v])=>!v.online&&v.terminal);if(old)this.editors.delete(old[0]);else throw new ControlFailure('HostBusy','Live Editor registry capacity reached.');}
    if(previous)this.disconnect(previous.connection);
    this.editors.set(i.instanceId,{identity:i,manifest:p.manifest,key,connection,online:true,counter:0,advanced:this.clock(),pollCounter:0,lastPoll:null,readiness:null,terminal:null});
    return editorReply({registered:true,instanceId:i.instanceId,sessionGeneration:i.sessionGeneration});
  }
  private editor(connection:string,input:unknown):LiveEditor {
    const p=validate('EditorSelector',input),e=this.editors.get(p.instanceId);
    if(!e||!e.online||e.connection!==connection||e.identity.sessionGeneration!==p.sessionGeneration)throw new ControlFailure('EditorBindingInvalid','Editor session is no longer current.');
    this.requirePair(e.key);return e;
  }
  private verifyBindingGrant(delivery:Delivery):void {
    if(delivery.bindingGrantId===delivery.permit.grantId)return;
    const grant=this.authority.verifyGrant(delivery.bindingGrantId,delivery.actor.principalId);
    if(grant.taskId!==delivery.permit.taskId)throw new ControlFailure('ScopeMismatch','Binding Task changed.');
  }
  poll(connection:string,input:unknown):EditorReply {
    const p=validate('EditorPoll',input),e=this.editor(connection,{instanceId:p.instanceId,sessionGeneration:p.sessionGeneration});
    if(p.heartbeat<e.counter)throw new ControlFailure('StateConflict','Main-thread heartbeat moved backwards.');
    ++e.pollCounter;e.lastPoll=this.clock();
    if(p.heartbeat>e.counter){e.counter=p.heartbeat;e.advanced=this.clock();e.readiness=p.readiness;}
    const commands:JsonValue[]=[];
    for(const d of this.deliveries.values())if(d.editor===e&&!d.sent&&commands.length<4){
      let g;
      try{this.verifyBindingGrant(d);g=this.authority.verifyGrant(d.permit.grantId,d.actor.principalId);this.authority.verifyInvocationPermit(d.actor,d.permit,d.invocation.parameters);assertDeadline(d.deadline);}
      catch(error){this.deliveries.delete(d.id);clearTimeout(d.timer);d.reject(error);continue;}
      const v=d.invocation;
      const command={deliveryId:d.id,deadline:d.deadline,grant:g,permit:d.permit,parameters:v.parameters,target:{schemaVersion:2,issuerId:d.permit.issuerId,hostEpoch:d.permit.hostEpoch,principalId:d.actor.principalId,taskId:g.taskId,grantId:g.grantId,toolId:v.toolId,resource:v.resource,projectId:v.projectId,workspaceId:v.workspaceId,editorInstanceId:v.editorInstanceId,sessionGeneration:v.sessionGeneration,connectionNonce:d.actor.connectionNonce,operationId:v.operationId,idempotencyKey:v.idempotencyKey}};
      const size=Buffer.byteLength(JSON.stringify(command));
      if(size>24576){this.deliveries.delete(d.id);clearTimeout(d.timer);d.reject(new ControlFailure('RequestTooLarge','Approved invocation cannot fit a Bridge frame.'));continue;}
      if(Buffer.byteLength(JSON.stringify(commands))+size>24576)break;
      d.sent=true;commands.push(command);
    }
    return editorReply({commands});
  }
  recheck(connection:string,input:unknown):EditorReply {
    const p=validate('EditorRecheck',input),e=this.editor(connection,{instanceId:p.instanceId,sessionGeneration:p.sessionGeneration}),d=this.deliveries.get(p.deliveryId);
    if(!d||d.editor!==e)throw new ControlFailure('Cancelled','Delivery was cancelled or expired.');
    this.verifyBindingGrant(d);assertDeadline(d.deadline);this.authority.verifyInvocationPermit(d.actor,d.permit,d.invocation.parameters);
    return editorReply({snapshot:this.authority.snapshot(d.actor.connectionNonce,p.challenge)});
  }
  complete(connection:string,input:unknown):EditorReply {
    const p=validate('EditorCompletion',input),e=this.editor(connection,{instanceId:p.instanceId,sessionGeneration:p.sessionGeneration}),d=this.deliveries.get(p.deliveryId);
    if(!d||d.editor!==e)throw new ControlFailure('Cancelled','Delivery is no longer pending.');
    this.deliveries.delete(d.id);clearTimeout(d.timer);
    try{
      this.verifyBindingGrant(d);assertDeadline(d.deadline);this.authority.verifyInvocationPermit(d.actor,d.permit,d.invocation.parameters);
      if(!p.outcome.ok){const error=p.outcome.error;if(!error)throw new ControlFailure('InvalidSchema','Failed completion requires an error.');throw new ControlFailure(error.code,error.message,error.retryable);}
      if(p.outcome.error!==null)throw new ControlFailure('InvalidSchema','Successful completion cannot carry an error.');
      // Read results are validated by the concrete handler envelope, never cached as live state.
      const result=p.outcome.result as Record<string,JsonValue>;
      if(!result||result.source!=='EditorMainThread'||result.instanceId!==e.identity.instanceId||result.sessionGeneration!==e.identity.sessionGeneration||typeof result.heartbeat!=='number')throw new ControlFailure('InvalidSchema','Invalid Editor observation.');
      const response=editorReply(p.outcome.result),contract=editorTool(d.invocation.toolId)!;validate(contract.reply,response);
      if(contract.resourceKind==='Scene'){
        const read=result.read as {sceneId:string;revision:string;object?:{objectId:string}},parameters=d.invocation.parameters as {expectedRevision:string;objectId?:string};
        if(read.sceneId!==d.invocation.resource.resourceId||read.revision!==parameters.expectedRevision||
            (d.invocation.toolId==='editor_get_object'&&read.object?.objectId!==parameters.objectId))
          throw new ControlFailure('ScopeMismatch','Editor result does not match the approved scene/object revision.');
      }
      d.resolve(response);
    }catch(error){d.reject(error);}return editorReply({accepted:true});
  }
  unregister(connection:string,input:unknown):EditorReply {const e=this.editor(connection,input);e.terminal='Exited';this.disconnect(connection);return editorReply({unregistered:true});}
  disconnect(connection:string):void {
    for(const e of this.editors.values())if(e.connection===connection)e.online=false;
    for(const[id,b]of this.bindings)if(b.connection===connection||!this.editors.get(b.instanceId)?.online)this.bindings.delete(id);
    for(const[id,d]of this.deliveries)if(d.editor.connection===connection||d.actor.connectionNonce===connection){clearTimeout(d.timer);this.deliveries.delete(id);d.reject(new ControlFailure('EditorUnavailable','Editor or requesting session disconnected.',true));}
  }
  markCrashed(instanceId:string):void {const e=this.editors.get(instanceId);if(e){e.terminal='Crashed';this.disconnect(e.connection);}}
  private observation(e:LiveEditor):JsonValue {
    const responsive=e.counter>0&&this.clock()-e.advanced<2000;
    const starting=e.counter===0&&this.clock()-e.advanced<2000;
    return {identity:e.identity,state:e.terminal??(!e.online?'Disconnected':starting?'Connected':!responsive?'Unresponsive':e.readiness?.state??'Connected'),ipcConnected:e.online,mainThreadResponsive:e.online&&responsive,heartbeat:e.counter,transportHeartbeat:e.pollCounter,transportObservedAt:e.lastPoll===null?null:new Date(e.lastPoll).toISOString(),observedAt:new Date(this.clock()).toISOString(),source:'HostObservation'};
  }
  hasConnected():boolean{return [...this.editors.values()].some(e=>e.online);}
  async agent(method:string,actor:InvocationBinding,input:unknown,deadline:string):Promise<EditorReply> {
    assertDeadline(deadline);
    if(method==='editor_get_instances'){
      const p=validate('EditorDiscoveryInput',input),grant=this.authority.verifyGrant(p.grantId,actor.principalId);
      const request:InvocationRequest={schemaVersion:2,grantId:p.grantId,toolId:method,resource:{kind:'EditorProject',resourceId:p.projectId},projectId:p.projectId,workspaceId:grant.scope.workspaceId,editorInstanceId:null,sessionGeneration:null,parameters:{projectId:p.projectId},operationId:p.invocationId,idempotencyKey:p.idempotencyKey};
      this.authority.verifyInvocationPermit(actor,this.authority.issueInvocationPermit(actor,request),request.parameters);
      return editorReply({source:'HostObservation',instances:[...this.editors.values()].filter(e=>e.identity.projectId===p.projectId&&e.identity.workspaceId===grant.scope.workspaceId).map(e=>this.observation(e))});
    }
    const contract=editorTool(method);if(!contract)throw new ControlFailure('PermissionDenied','Editor tool unavailable.');
    const p=validate(contract.input,input) as import('./contracts.generated.js').EditorBindInput|import('./contracts.generated.js').EditorQueryInput|import('./contracts.generated.js').SceneHierarchyToolInput|import('./contracts.generated.js').SceneSelectionToolInput|import('./contracts.generated.js').SceneObjectToolInput;
    const parameters='parameters' in p?p.parameters:{};
    const grant=this.authority.verifyGrant(p.grantId,actor.principalId);
    if(grant.scope.editorInstanceId!==p.instanceId||grant.scope.sessionGeneration!==p.sessionGeneration)throw new ControlFailure('ScopeMismatch','Requested Editor is outside approved scope.');
    const e=this.editors.get(p.instanceId);
    if(!e||!e.online)throw new ControlFailure('EditorUnavailable','No authorized live Editor is available.',true);
    this.requirePair(e.key);
    if(method!=='editor_bind_instance'&&!e.manifest.tools.some(tool=>tool.toolId===method))throw new ControlFailure('PermissionDenied','This Editor has not implemented the requested capability.');
    const sceneRead=contract.resourceKind==='Scene';
    const resource=sceneRead?{kind:'Scene' as const,resourceId:(parameters as {sceneId:string}).sceneId}:{kind:'EditorInstance' as const,resourceId:p.instanceId};
    const request:InvocationRequest={schemaVersion:2,grantId:p.grantId,toolId:method,resource,projectId:e.identity.projectId,workspaceId:e.identity.workspaceId,editorInstanceId:p.instanceId,sessionGeneration:p.sessionGeneration,parameters,operationId:p.invocationId,idempotencyKey:p.idempotencyKey};
    const permit=this.authority.issueInvocationPermit(actor,request);this.authority.verifyInvocationPermit(actor,permit,request.parameters);
    if(e.identity.sessionGeneration!==p.sessionGeneration)throw new ControlFailure('EditorBindingInvalid','Editor generation changed.');
    if(method==='editor_bind_instance'){
      const existing=[...this.bindings].find(([,b])=>b.connection===actor.connectionNonce&&b.grantId===grant.grantId&&b.operationId===p.invocationId);
      if(existing)return editorReply({bindingId:existing[0],instanceId:p.instanceId,sessionGeneration:p.sessionGeneration});
      if(this.bindings.size>=256)throw new ControlFailure('HostBusy','Binding capacity reached.');
      const bindingId=randomUUID();this.bindings.set(bindingId,{connection:actor.connectionNonce,instanceId:p.instanceId,generation:p.sessionGeneration,grantId:grant.grantId,operationId:p.invocationId});return editorReply({bindingId,instanceId:p.instanceId,sessionGeneration:p.sessionGeneration});
    }
    const b=this.bindings.get((p as unknown as {bindingId:string}).bindingId);
    if(!b||b.connection!==actor.connectionNonce||b.instanceId!==p.instanceId||b.generation!==p.sessionGeneration||(!sceneRead&&b.grantId!==grant.grantId))throw new ControlFailure('EditorBindingInvalid','An exact authorized binding for this connection is required.');
    if(sceneRead){
      const bindingGrant=this.authority.verifyGrant(b.grantId,actor.principalId);
      if(bindingGrant.taskId!==grant.taskId)throw new ControlFailure('ScopeMismatch','Scene Grant must belong to the binding Task.');
    }
    if(this.clock()-e.advanced>=2000||e.counter===0)throw new ControlFailure('EditorUnresponsive','Editor main thread is not advancing.',true);
    const key=permit.permitId,existing=this.inflight.get(key);if(existing)return existing;
    if(this.deliveries.size>=32||[...this.deliveries.values()].filter(d=>d.editor===e).length>=8)throw new ControlFailure('QueueFull','Editor request inbox is full.',true);
    const pending=new Promise<EditorReply>((resolve,reject)=>{
      const id=randomUUID(),timer=setTimeout(()=>{this.deliveries.delete(id);reject(new ControlFailure('DeadlineExceeded','Editor request deadline elapsed.',true));},Math.max(1,Date.parse(deadline)-this.clock()));
      this.deliveries.set(id,{id,editor:e,actor,invocation:request,permit,deadline,bindingGrantId:b.grantId,sent:false,resolve,reject,timer});
    });this.inflight.set(key,pending);
    try{return await pending;}finally{this.inflight.delete(key);}
  }
  close():void{clearInterval(this.monitor);for(const e of this.editors.values())this.disconnect(e.connection);}
  failure(error:unknown):EditorReply{return editorReply({error:publicError(error)});}
}
