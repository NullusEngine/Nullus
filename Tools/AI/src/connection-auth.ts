import { createHmac, timingSafeEqual } from 'node:crypto';
import type { AuthenticationParameters, HostChallenge, IpcRequest, Principal } from './contracts.generated.js';
import { signingBytes, verifyValue } from './signatures.js';
import { ControlFailure } from './errors.js';

export type ConnectionIdentity = {kind:'registered';principal:Principal;publicKey:string} | {kind:'console';publicKey:string} | {kind:'enrollment';publicKey:string} | {kind:'editor';publicKey:string} | {kind:'bootstrap';token:string};
export function authPayload(challenge:HostChallenge,parameters:Omit<AuthenticationParameters,'proof'>):unknown { return {challenge,parameters}; }
export function requestPayload(challenge:HostChallenge,request:IpcRequest):unknown { const {proof:_proof,...body}=request;return {challenge,request:body}; }
export function tokenProof(token:string,domain:string,payload:unknown):string { return createHmac('sha256',Buffer.from(token,'hex')).update(signingBytes(domain,payload)).digest('base64url'); }
export function tokenMatches(token:string,domain:string,payload:unknown,signature:string):boolean {
  const expected=Buffer.from(tokenProof(token,domain,payload));const actual=Buffer.from(signature);
  return actual.length===expected.length && timingSafeEqual(actual,expected);
}
export function verifyRequest(identity:ConnectionIdentity,challenge:HostChallenge,request:IpcRequest):void {
  const proof=request.proof;
  if (!proof || (identity.kind==='bootstrap'?!tokenMatches(identity.token,'request',requestPayload(challenge,request),proof):!verifyValue(identity.publicKey,'request',requestPayload(challenge,request),proof))) throw new ControlFailure('AuthenticationFailed','Request proof is invalid.');
}
