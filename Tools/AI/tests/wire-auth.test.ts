import {test} from 'node:test';
import assert from 'node:assert/strict';
import {createConnection,type Socket} from 'node:net';
import {randomUUID} from 'node:crypto';
import {ControlHost} from '../src/control-host.js';
import {readLines,sendLine} from '../src/framing.js';
import {authPayload,requestPayload} from '../src/connection-auth.js';
import {signValue} from '../src/signatures.js';
import {validate} from '../src/validation.js';
import {handshake,PROTOCOL} from '../src/version.js';
import type {ClientCredential,HostChallenge,IpcRequest,IpcResponse,JsonValue} from '../src/contracts.generated.js';
import {temporary,future,logCapture} from './helpers.js';
import {provision,enrollOnline,nonce} from './auth-helpers.js';

class Peer {
  readonly socket:Socket;readonly session=randomUUID();challenge:HostChallenge|undefined;
  private pending:{resolve:(value:IpcResponse)=>void;reject:(error:unknown)=>void;timer:NodeJS.Timeout}|undefined;
  constructor(port:number){this.socket=createConnection({host:'127.0.0.1',port});this.socket.on('error',error=>{this.pending?.reject(error);});readLines(this.socket,raw=>{const response=validate('SignedResponse',raw).body;const pending=this.pending;if(pending){clearTimeout(pending.timer);this.pending=undefined;pending.resolve(response);}},error=>this.pending?.reject(error));}
  request(method:string,params:Record<string,JsonValue>={}):IpcRequest{return {protocol:PROTOCOL,method,context:{requestId:randomUUID(),sessionId:this.session,taskId:null,deadline:future(),idempotencyKey:null},params};}
  async send(request:IpcRequest):Promise<IpcResponse>{return new Promise((resolve,reject)=>{const timer=setTimeout(()=>{this.socket.destroy();reject(new Error('Wire timeout'));},5000);this.pending={resolve,reject,timer};sendLine(this.socket,request);});}
  async hello(){const result=await this.send(this.request('hello',{component:handshake('test-client') as unknown as JsonValue,clientNonce:nonce()}));assert.ok(result.ok);this.challenge=validate('HostChallenge',result.result);}
  async auth(key:ClientCredential,role:'client'|'console'='client'){const parameters={role,publicKey:key.publicKey,clientName:null,expiresAt:null};return this.send(this.request('authenticate',{...parameters,proof:signValue(key,'authenticate',authPayload(this.challenge!,parameters))}));}
  signed(request:IpcRequest,key:ClientCredential):IpcRequest{return {...request,proof:signValue(key,'request',requestPayload(this.challenge!,request))};}
  close(){if(this.pending)clearTimeout(this.pending.timer);this.socket.destroy();}
}
test('real signed IPC binds request IDs, session, challenge and operator role; replay/tampering cannot upgrade',async()=>{
  const dir=temporary(),identity=provision(dir.root),host=new ControlHost({stateDirectory:dir.root,logger:logCapture().logger}),port=await host.start();
  const actor=await enrollOnline(port,identity);actor.client.close();const peers:Peer[]=[];
  try{
    const first=new Peer(port);peers.push(first);await first.hello();assert.equal((await first.auth(actor.key)).ok,true);
    const request=first.signed(first.request('control_health'),actor.key);assert.equal((await first.send(request)).ok,true);
    const replay=await first.send(request);assert.ok(!replay.ok);assert.equal(replay.error.code,'ReplayDetected');
    const tampered={...request,context:{...request.context,requestId:randomUUID()},method:'console_list'};const denied=await first.send(tampered);assert.ok(!denied.ok);assert.equal(denied.error.code,'AuthenticationFailed');
    const second=new Peer(port);peers.push(second);await second.hello();assert.equal((await second.auth(actor.key)).ok,true);
    const cross=await second.send(request);assert.ok(!cross.ok);assert.equal(cross.error.code,'AuthenticationRequired');
    const operator=new Peer(port);peers.push(operator);await operator.hello();const wrongRole=await operator.auth(actor.key,'console');assert.ok(!wrongRole.ok);assert.equal(wrongRole.error.code,'PermissionDenied');
    const challengeReplay=new Peer(port);peers.push(challengeReplay);await challengeReplay.hello();const params={role:'client',publicKey:actor.key.publicKey,clientName:null,expiresAt:null};const oldProof=signValue(actor.key,'authenticate',authPayload(first.challenge!,params as {role:'client';publicKey:string;clientName:null;expiresAt:null}));
    const deniedChallenge=await challengeReplay.send(challengeReplay.request('authenticate',{...params,proof:oldProof}));assert.ok(!deniedChallenge.ok);assert.equal(deniedChallenge.error.code,'AuthenticationFailed');
  }finally{for(const peer of peers)peer.close();await host.close();dir.cleanup();}
});
