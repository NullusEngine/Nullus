import { createPrivateKey, createPublicKey, generateKeyPairSync, sign, verify } from 'node:crypto';
import type { ClientCredential, HostTrust } from './contracts.generated.js';
import { canonicalJson } from './json.js';
import { ControlFailure } from './errors.js';
import { validate } from './validation.js';

export function newCredential(): ClientCredential {
  const pair = generateKeyPairSync('ed25519');
  return validate('ClientCredential', { schemaVersion:2, publicKey:pair.publicKey.export({format:'der',type:'spki'}).toString('base64url'), privateKey:pair.privateKey.export({format:'der',type:'pkcs8'}).toString('base64url') });
}
export function checkCredential(value: unknown): ClientCredential {
  const credential = validate('ClientCredential',value);
  try {
    const derived = createPublicKey(createPrivateKey({key:Buffer.from(credential.privateKey,'base64url'),format:'der',type:'pkcs8'}));
    if (derived.asymmetricKeyType !== 'ed25519' || derived.export({format:'der',type:'spki'}).toString('base64url') !== credential.publicKey) throw new Error('mismatch');
  } catch { throw new ControlFailure('AuthenticationFailed','Invalid local client key pair.'); }
  return credential;
}
export function signingBytes(domain: string, payload: unknown): Buffer {
  return Buffer.from(`Nullus-AI/${domain}/v2\n${canonicalJson(payload)}`, 'utf8');
}
export function signValue(credential: ClientCredential, domain: string, payload: unknown): string {
  return sign(null, signingBytes(domain,payload), createPrivateKey({key:Buffer.from(credential.privateKey,'base64url'),format:'der',type:'pkcs8'})).toString('base64url');
}
export function verifyValue(publicKey: string, domain: string, payload: unknown, signature: string): boolean {
  try {
    const key = createPublicKey({key:Buffer.from(validate('PublicKey',publicKey),'base64url'),format:'der',type:'spki'});
    const bytes = Buffer.from(validate('Signature',signature),'base64url');
    return key.asymmetricKeyType === 'ed25519' && key.export({format:'der',type:'spki'}).toString('base64url')===publicKey && bytes.toString('base64url') === signature && verify(null,signingBytes(domain,payload),key,bytes);
  } catch { return false; }
}
export function unsigned<T extends { signature: string }>(value: T): Omit<T,'signature'> {
  const {signature: _signature, ...payload} = value; return payload;
}
export function verifyRoot(trust: HostTrust, domain: string, value: {signature:string}): void {
  if (!verifyValue(trust.publicKey,domain,unsigned(value),value.signature)) throw new ControlFailure('PermitInvalid','Signature verification failed.');
}
