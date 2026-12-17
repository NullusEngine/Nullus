import { createConnection, type Socket } from 'node:net';
import { randomBytes, randomUUID } from 'node:crypto';
import type { AuthenticationParameters, AuthenticationResult, ClientCredential, ComponentHandshake, HostChallenge, HostTrust, IpcRequest, IpcResponse, JsonValue } from './contracts.generated.js';
import { ControlFailure } from './errors.js';
import { readLines, sendLine } from './framing.js';
import { assertDeadline, validate } from './validation.js';
import { assertProtocol, COMPONENT_VERSION, handshake, PROTOCOL } from './version.js';
import { authPayload, requestPayload, tokenProof } from './connection-auth.js';
import { checkCredential, signValue, verifyValue } from './signatures.js';

export interface ClientOptions { trust:HostTrust; credential?:ClientCredential; role?:AuthenticationParameters['role']; bootstrapToken?:string; clientName?:string; expiresAt?:string; component?:ComponentHandshake; }
export class ControlClient {
  private readonly session=randomUUID();
  private challenge:HostChallenge|undefined;
  authentication:AuthenticationResult|undefined;
  private readonly pending=new Map<string,{resolve:(response:IpcResponse)=>void;reject:(error:unknown)=>void;timer:NodeJS.Timeout}>();
  private constructor(private readonly socket:Socket,private readonly options:ClientOptions) {
    const failed=()=>this.failAll(new ControlFailure('HostUnavailable','Control Host connection is unavailable.',true));
    socket.on('error',failed);socket.on('close',failed);
    readLines(socket,raw=>{
      try {
        const signed=validate('SignedResponse',raw),{signature,...payload}=signed;
        if (!verifyValue(options.trust.publicKey,'response',payload,signature) || (this.challenge && signed.hostEpoch!==this.challenge.hostEpoch)) throw new ControlFailure('HostIdentityMismatch','Host response identity/signature mismatch.');
        const response=signed.body;
        if(response.requestId===null)throw new ControlFailure(response.ok?'HostUnavailable':response.error.code,response.ok?'Uncorrelated response':response.error.message);
        const entry=this.pending.get(response.requestId);
        if(!entry)throw new ControlFailure('HostUnavailable','Unmatched Host response.');
        clearTimeout(entry.timer);this.pending.delete(response.requestId);entry.resolve(response);
      }catch(error){this.failAll(error);socket.destroy();}
    },error=>{this.failAll(error);socket.destroy();});
  }
  private failAll(error:unknown):void {for(const entry of this.pending.values()){clearTimeout(entry.timer);entry.reject(error);}this.pending.clear();}
  get connectionNonce():string {if(!this.challenge)throw new ControlFailure('AuthenticationRequired','Not connected.');return this.challenge.connectionNonce;}
  get hostEpoch():string {if(!this.challenge)throw new ControlFailure('AuthenticationRequired','Not connected.');return this.challenge.hostEpoch;}
  static async connect(port:number,options:ClientOptions):Promise<ControlClient> {
    if(!Number.isInteger(port)||port<1||port>65535)throw new ControlFailure('InvalidSchema','A loopback port from 1 to 65535 is required.');
    validate('HostTrust',options.trust);if(options.credential)checkCredential(options.credential);
    const socket=createConnection({host:'127.0.0.1',port}),client=new ControlClient(socket,options);
    try {
      await new Promise<void>((resolve,reject)=>{
        const timer=setTimeout(()=>{socket.destroy();reject(new ControlFailure('HostUnavailable','Host connection timed out.',true));},3000);
        socket.once('connect',()=>{clearTimeout(timer);resolve();});socket.once('error',()=>{clearTimeout(timer);reject(new ControlFailure('HostUnavailable','Control Host is unavailable.',true));});
      });
      const clientNonce=randomBytes(32).toString('hex');
      const challenge=validate('HostChallenge',await client.call('hello',{component:(options.component??handshake('mcp-adapter')) as unknown as JsonValue,clientNonce}));
      assertProtocol(challenge.component.protocol);assertDeadline(challenge.expiresAt);
      if(challenge.issuerId!==options.trust.issuerId || challenge.clientNonce!==clientNonce || challenge.sessionId!==client.session || challenge.component.component!=='control-host' || challenge.component.componentVersion!==COMPONENT_VERSION || !challenge.component.schemaVersions.includes(2))throw new ControlFailure('HostIdentityMismatch','Host challenge identity/version mismatch.');
      client.challenge=challenge;
      const role=options.role??'client';
      const parameters={role,publicKey:options.credential?.publicKey??null,clientName:options.clientName??null,expiresAt:options.expiresAt??null};
      let proof:string;
      if(role==='bootstrap') {
        if(!options.bootstrapToken||!/^[0-9a-f]{64}$/.test(options.bootstrapToken))throw new ControlFailure('AuthenticationRequired','Legacy bootstrap health token is required.');
        proof=tokenProof(options.bootstrapToken,'authenticate',authPayload(challenge,parameters));
      }else{
        if(!options.credential)throw new ControlFailure('AuthenticationRequired','A local client credential is required.');
        proof=signValue(options.credential,'authenticate',authPayload(challenge,parameters));
      }
      client.authentication=validate('AuthenticationResult',await client.call('authenticate',{...parameters,proof}));
      return client;
    }catch(error){client.close();throw error;}
  }
  async call(method:string,params:Record<string,JsonValue>={},deadline=new Date(Date.now()+5000).toISOString(),taskId:string|null=null):Promise<Extract<IpcResponse,{ok:true}>['result']> {
    assertDeadline(deadline);
    if(this.socket.destroyed)throw new ControlFailure('HostUnavailable','Control connection is closed.',true);
    const request:IpcRequest=validate('IpcRequest',{protocol:PROTOCOL,method,params,context:{requestId:randomUUID(),sessionId:this.session,taskId,deadline,idempotencyKey:null}});
    if(this.authentication && this.challenge) {
      request.proof=this.options.role==='bootstrap'?tokenProof(this.options.bootstrapToken!,'request',requestPayload(this.challenge,request)):signValue(this.options.credential!,'request',requestPayload(this.challenge,request));
    }
    if(this.pending.size>=16)throw new ControlFailure('HostBusy','Too many pending Control requests.',true);
    const response=await new Promise<IpcResponse>((resolve,reject)=>{
      const timer=setTimeout(()=>{this.pending.delete(request.context.requestId);reject(new ControlFailure('DeadlineExceeded','Control request timed out.',true));this.close();},Math.min(Date.parse(deadline)-Date.now(),5000));
      this.pending.set(request.context.requestId,{resolve,reject,timer});
      try{sendLine(this.socket,request);}catch(error){clearTimeout(timer);this.pending.delete(request.context.requestId);reject(error);}
    });
    if(!response.ok)throw new ControlFailure(response.error.code,response.error.message,response.error.retryable);
    return response.result;
  }
  close():void {this.failAll(new ControlFailure('HostUnavailable','Control connection closed.',true));this.socket.destroy();}
}
