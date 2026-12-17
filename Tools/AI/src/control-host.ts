import { createServer, type Server, type Socket } from 'node:net';
import { randomBytes } from 'node:crypto';
import type { AuthenticationResult, HostChallenge, HostHealth, IpcRequest, IpcResponse } from './contracts.generated.js';
import { authPayload, tokenMatches, verifyRequest, type ConnectionIdentity } from './connection-auth.js';
import { ControlFailure, publicError } from './errors.js';
import { readLines, sendLine } from './framing.js';
import { Logger } from './logger.js';
import { OperationStore } from './operation-store.js';
import { assertDeadline, validate } from './validation.js';
import { assertComponent, assertProtocol, COMPONENT_VERSION, handshake, PROTOCOL } from './version.js';
import { loadAuthorityState, type AuthorityState } from './authority-state.js';
import { ControlDatabase } from './database.js';
import { CapabilityAuthority } from './capability-authority.js';
import { signValue, verifyValue } from './signatures.js';
import { RateBudget } from './rate-limit.js';
import {EDITOR_TOOLS,editorTool} from './editor-tools.js';
import {EditorRegistry} from './editor-registry.js';

export interface HostOptions { stateDirectory:string; port?:number; logger?:Logger; bootstrap?:{token:string;expiresAt:string}; }
interface Connection { identity:ConnectionIdentity|undefined; challenge:HostChallenge|undefined; sessionId:string|undefined; seen:Map<string,number>; budget:RateBudget; }
export class ControlHost {
  private readonly database:ControlDatabase;
  private readonly store:OperationStore;
  private readonly state:AuthorityState;
  private readonly authority:CapabilityAuthority;
  private readonly editors:EditorRegistry;
  private readonly server:Server;
  private readonly sockets=new Map<Socket,Connection>();
  private readonly logger:Logger;
  private readonly globalBudget=new RateBudget(256,128);
  private readonly connectionBudget=new RateBudget(32,8);
  private closing:Promise<void>|undefined;
  constructor(private readonly options:HostOptions) {
    this.logger=options.logger??new Logger();
    this.state=loadAuthorityState(options.stateDirectory);
    if (options.bootstrap) {
      validate('Nonce',options.bootstrap.token); assertDeadline(options.bootstrap.expiresAt);
    }
    this.database=new ControlDatabase(options.stateDirectory);
    try { this.store=new OperationStore(this.database); this.authority=new CapabilityAuthority(this.database,this.state);this.editors=new EditorRegistry(this.database,this.authority); }
    catch(error) {this.database.close();throw error;}
    this.server=createServer(socket=>this.accept(socket));this.server.maxConnections=32;
  }
  health():HostHealth {
    // Health discloses no project, instance count, path, key or user identity.
    return validate('HostHealth',{schemaVersion:2,status:'Ready',hostVersion:COMPONENT_VERSION,protocol:PROTOCOL,editorConnected:this.editors.hasConnected(),executionEnabled:false,authorizationMode:'principal-capability',capabilities:['control_health','principal_get_self','authorization_request','authorization_get_request','authorization_get_grant','authorization_prepare_invocation','operations_get',...Object.keys(EDITOR_TOOLS)]});
  }
  async start():Promise<number> {
    try {
      await new Promise<void>((resolve,reject)=>{
        this.server.once('error',reject);this.server.listen({host:'127.0.0.1',port:this.options.port??0,exclusive:true},()=>{this.server.off('error',reject);resolve();});
      });
      this.server.on('error',()=>this.logger.write('host_listener_error',{code:'InternalError'}));
      const address=this.server.address();if (!address||typeof address==='string') throw new Error('Missing local listener');
      this.logger.write('host_ready',{port:address.port,version:COMPONENT_VERSION});return address.port;
    } catch(error) {
      this.database.close();
      if ((error as NodeJS.ErrnoException).code==='EADDRINUSE') throw new ControlFailure('PortInUse','Requested loopback port is already in use.');
      throw error;
    }
  }
  private accept(socket:Socket):void {
    if (this.closing || socket.remoteAddress!=='127.0.0.1') {socket.destroy();return;}
    try {this.connectionBudget.take();}catch{socket.destroy();return;}
    const connection:Connection={identity:undefined,challenge:undefined,sessionId:undefined,seen:new Map(),budget:new RateBudget(64,32)};
    this.sockets.set(socket,connection);socket.setNoDelay(true);socket.setTimeout(5000,()=>socket.destroy());
    socket.on('error',()=>this.logger.write('ipc_connection_error',{code:'HostUnavailable'}));
    socket.once('close',()=>{this.editors.disconnect(connection.challenge?.connectionNonce??'');this.sockets.delete(socket);});
    const respond=(body:IpcResponse)=>{
      validate('IpcResponse',body);
      const payload={body,hostEpoch:this.authority.hostEpoch};
      sendLine(socket,{...payload,signature:signValue(this.state.rootKey,'response',payload)});
    };
    let ended=false;
    const rejectFrame=(error:unknown)=>{
      if (ended) return;ended=true;
      const exposed=publicError(error);this.logger.write('frame_rejected',{code:exposed.code,correlationId:exposed.correlationId});
      try {respond({requestId:null,ok:false,error:exposed});socket.end();}catch{socket.destroy();}
      socket.pause();setTimeout(()=>socket.destroy(),100).unref();
    };
    readLines(socket,raw=>{
      if (ended) return;
      const handle=async()=>{
      let requestId:string|null=null;
      try {
        this.globalBudget.take();connection.budget.take();
        const request=validate('IpcRequest',raw);requestId=request.context.requestId;
        assertProtocol(request.protocol);assertDeadline(request.context.deadline);
        // Heartbeat sessions must not rotate generation every 1024 polls. A
        // signed Editor frame has <=10s validity; expired IDs can be discarded
        // because replayed frames then fail the mandatory deadline check.
        if(connection.identity?.kind==='editor'){
          if(Date.parse(request.context.deadline)-Date.now()>10000)throw new ControlFailure('InvalidSchema','Editor frame validity cannot exceed ten seconds.');
          for(const[id,expires]of connection.seen)if(expires<=Date.now())connection.seen.delete(id);
        }
        if (connection.seen.has(requestId)) throw new ControlFailure('ReplayDetected','Connection request ID was already used.');
        if (connection.seen.size>=1024) throw new ControlFailure('RateLimited','Connection request budget exhausted; reconnect.',true);
        connection.seen.set(requestId,Date.parse(request.context.deadline));
        if (request.method==='hello') {
          if (connection.challenge) throw new ControlFailure('StateConflict','Connection challenge already exists.');
          const params=validate('HelloParameters',request.params);assertComponent(params.component);
          connection.sessionId=request.context.sessionId;
          connection.challenge=validate('HostChallenge',{schemaVersion:2,component:handshake('control-host'),issuerId:this.state.issuerId,hostEpoch:this.authority.hostEpoch,connectionNonce:randomBytes(32).toString('hex'),clientNonce:params.clientNonce,sessionId:connection.sessionId,expiresAt:new Date(Date.now()+5000).toISOString()});
          respond({requestId,ok:true,result:connection.challenge});return;
        }
        if (!connection.challenge || connection.sessionId!==request.context.sessionId) throw new ControlFailure('AuthenticationRequired','A pinned Host challenge and bound session are required.');
        if (request.method==='authenticate') {
          if (connection.identity) throw new ControlFailure('StateConflict','Connection is already authenticated.');
          assertDeadline(connection.challenge.expiresAt);
          const params=validate('AuthenticationParameters',request.params);
          const {proof,...identity}=params;const payload=authPayload(connection.challenge,identity);
          let response:AuthenticationResult;
          if (params.role==='bootstrap') {
            const bootstrap=this.options.bootstrap;
            if (!bootstrap || Date.parse(bootstrap.expiresAt)<=Date.now() || params.publicKey!==null || params.clientName!==null || params.expiresAt!==null || !tokenMatches(bootstrap.token,'authenticate',payload,proof)) throw new ControlFailure('AuthenticationFailed','Bootstrap health access is disabled or invalid.');
            connection.identity={kind:'bootstrap',token:bootstrap.token};response={schemaVersion:2,access:'bootstrap-health',principal:null,approval:null};
          } else {
            if (!params.publicKey || !verifyValue(params.publicKey,'authenticate',payload,proof)) throw new ControlFailure('AuthenticationFailed','Client key proof is invalid.');
            if (params.role==='console') {
              if (params.publicKey!==this.state.operatorPublicKey || params.clientName!==null || params.expiresAt!==null) throw new ControlFailure('PermissionDenied','Operator key is required.');
              connection.identity={kind:'console',publicKey:params.publicKey};response={schemaVersion:2,access:'console',principal:null,approval:null};
            } else if (params.role==='enrollment') {
              if(this.editors.hasPair(params.publicKey))throw new ControlFailure('PermissionDenied','An Editor pairing key cannot enroll as an Agent.');
              if (!params.clientName || !params.expiresAt) throw new ControlFailure('InvalidSchema','Enrollment needs a name and validity request.');
              const approval=this.authority.requestEnrollment({schemaVersion:2,clientName:params.clientName,publicKey:params.publicKey,expiresAt:params.expiresAt});
              connection.identity={kind:'enrollment',publicKey:params.publicKey};response={schemaVersion:2,access:'enrollment',principal:null,approval};
            } else if(params.role==='editor') {
              if(params.clientName!==null||params.expiresAt!==null)throw new ControlFailure('InvalidSchema','Editor authentication cannot change pairing.');
              this.editors.requirePair(params.publicKey);
              connection.identity={kind:'editor',publicKey:params.publicKey};response={schemaVersion:2,access:'editor',principal:null,approval:null};
            } else {
              if (params.clientName!==null || params.expiresAt!==null) throw new ControlFailure('InvalidSchema','Client authentication cannot alter enrollment.');
              const principal=this.authority.findPrincipalByKey(params.publicKey);
              connection.identity={kind:'registered',principal,publicKey:params.publicKey};response={schemaVersion:2,access:'registered',principal,approval:null};
            }
          }
          socket.setTimeout(30000);respond({requestId,ok:true,result:response});this.logger.write('client_authenticated',{requestId});return;
        }
        if (!connection.identity) throw new ControlFailure('AuthenticationRequired','Client authentication is required.');
        verifyRequest(connection.identity,connection.challenge,request);
        const result=await this.dispatch(connection,request,socket);if(!socket.destroyed)respond({requestId,ok:true,result});
      } catch(error) {
        const exposed=publicError(error);this.logger.write('request_rejected',{code:exposed.code,correlationId:exposed.correlationId,...(requestId?{requestId}:{})});
        try {respond({requestId,ok:false,error:exposed});}catch{socket.destroy();}
        if (['RateLimited','AuthenticationFailed','ProtocolIncompatible','ComponentIncompatible'].includes(exposed.code)) {ended=true;socket.end();socket.pause();setTimeout(()=>socket.destroy(),100).unref();}
      }
      };void handle();
    },rejectFrame);
  }
  private async dispatch(connection:Connection,request:IpcRequest,socket:Socket):Promise<Extract<IpcResponse,{ok:true}>['result']> {
    const actor=connection.identity!;
    if (actor.kind==='registered') this.authority.requirePrincipal(actor.principal.principalId);
    if (actor.kind==='bootstrap' && (!this.options.bootstrap || Date.parse(this.options.bootstrap.expiresAt)<=Date.now())) throw new ControlFailure('AuthenticationFailed','Bootstrap access expired.');
    if (request.method==='control_health') {validate('EmptyParameters',request.params);return this.health();}
    if (actor.kind==='console') return this.consoleDispatch(request);
    if(actor.kind==='editor'){
      this.editors.requirePair(actor.publicKey);const id=connection.challenge!.connectionNonce;
      if(request.method==='editor_register')return this.editors.register(actor.publicKey,id,socket,request.params);
      if(request.method==='editor_poll')return this.editors.poll(id,request.params);
      if(request.method==='editor_recheck')return this.editors.recheck(id,request.params);
      if(request.method==='editor_complete')return this.editors.complete(id,request.params);
      if(request.method==='editor_unregister')return this.editors.unregister(id,request.params);
      throw new ControlFailure('PermissionDenied','Editor transport cannot call Agent or Console methods.');
    }
    if (actor.kind==='enrollment') {
      if (request.method!=='enrollment_status') throw new ControlFailure('PermissionDenied','Pending enrollment has no capabilities.');
      return this.authority.getApproval(validate('IdQuery',request.params).id,actor.publicKey);
    }
    if (actor.kind!=='registered') throw new ControlFailure('PermissionDenied','Bootstrap is health-only and cannot approve, enroll or obtain capabilities.');
    const owner=actor.principal.principalId;
    if (request.method==='principal_get_self') {
      validate('EmptyParameters',request.params);
      return {schemaVersion:2,principal:this.authority.requirePrincipal(owner),activeConnections:[...this.sockets.values()].filter(c=>c.identity?.kind==='registered'&&c.identity.principal.principalId===owner).length};
    }
    if (request.method==='authorization_request') return this.authority.requestGrant(owner,request.params);
    if (request.method==='authorization_get_request') return this.authority.getApproval(validate('IdQuery',request.params).id,actor.publicKey);
    if (request.method==='authorization_get_grant') return this.authority.getGrant(validate('IdQuery',request.params).id,owner);
    const binding={principalId:owner,connectionNonce:connection.challenge!.connectionNonce};
    if(editorTool(request.method))return this.editors.agent(request.method,binding,request.params,request.context.deadline);
    if (request.method==='authorization_prepare_invocation') return this.authority.issueInvocationPermit(binding,request.params);
    if (request.method==='operations_get') {
      const query=validate('OperationQuery',request.params);
      const grant=this.authority.verifyGrant(query.grantId,owner);
      const operation=this.store.get(owner,query.operationId);
      if (operation.taskId!==grant.taskId) throw new ControlFailure('ScopeMismatch','Operation does not belong to the approved Task.');
      const invocation=validate('InvocationRequest',{schemaVersion:2,grantId:grant.grantId,toolId:'operations_get',resource:{kind:'Operation',resourceId:operation.operationId},projectId:null,workspaceId:null,editorInstanceId:null,sessionGeneration:null,parameters:{operationId:operation.operationId},operationId:query.invocationId,idempotencyKey:query.idempotencyKey});
      // Operation query is read-only; caching its result would return stale state.
      const permit=this.authority.issueInvocationPermit(binding,invocation);this.authority.verifyInvocationPermit(binding,permit,invocation.parameters);
      return operation;
    }
    throw new ControlFailure('PermissionDenied','No executable, engine or approval tool is available on the Agent channel.');
  }
  private consoleDispatch(request:IpcRequest):Extract<IpcResponse,{ok:true}>['result'] {
    if(request.method==='console_pair_editor')return this.editors.pair(request.params);
    if(request.method==='console_revoke_editor'){const p=validate('EditorPairSpec',request.params);return this.editors.revokePair(p.publicKey);}
    if (request.method==='console_list') {validate('EmptyParameters',request.params);return {schemaVersion:2,items:this.authority.listApprovals()};}
    if (request.method==='console_review') return this.authority.getApproval(validate('IdQuery',request.params).id);
    if (request.method==='console_decide') return this.authority.decide(request.params);
    if (request.method==='console_principal') return {schemaVersion:2,principal:this.authority.getPrincipal(validate('IdQuery',request.params).id),activeConnections:0};
    if (request.method==='console_grant') return this.authority.getGrant(validate('IdQuery',request.params).id);
    if (request.method==='console_revoke_grant') {const p=validate('RevisionMutation',request.params);if(p.action!=='Revoke') throw new ControlFailure('InvalidSchema','Only grant revocation is supported.');return this.authority.revokeGrant(p.id,p.expectedRevision);}
    if (request.method==='console_change_principal') {const p=validate('RevisionMutation',request.params);const principal=this.authority.changePrincipal(p.id,p.expectedRevision,p.action==='Revoke'?'Revoked':'Disabled');return {schemaVersion:2,principal,activeConnections:0};}
    if (request.method==='console_rotate_key') {validate('EmptyParameters',request.params);return this.authority.rotateSigningKey();}
    throw new ControlFailure('PermissionDenied','Unknown Console method.');
  }
  close():Promise<void> {
    this.closing??=new Promise<void>(resolve=>{
      this.editors.close();
      for (const socket of this.sockets.keys()) socket.destroy();
      const done=()=>{this.store.close();this.database.close();this.logger.write('host_stopped');resolve();};
      if(this.server.listening)this.server.close(done);else done();
    });return this.closing;
  }
}
