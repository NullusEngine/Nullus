import { existsSync, readFileSync, writeFileSync } from 'node:fs';
import { join } from 'node:path';
import { randomUUID } from 'node:crypto';
import type { ClientCredential, HostTrust } from './contracts.generated.js';
import { checkPrivateDirectory, protectPrivateDirectory, readPrivateJson, writePrivateJson } from './private-files.js';
import { checkCredential, newCredential } from './signatures.js';
import { ControlFailure } from './errors.js';
import { validate } from './validation.js';

export interface AuthorityState { issuerId: string; rootKey: ClientCredential; operatorPublicKey: string; }
export function initializeAuthorityState(directory: string): HostTrust {
  const root = protectPrivateDirectory(directory);
  if (existsSync(join(root,'authority.json')) || existsSync(join(root,'operator-key.json')) || existsSync(join(root,'host-trust.json')))
    throw new ControlFailure('StateConflict','Authority is already initialized or incomplete; do not overwrite existing trust.');
  const rootKey = newCredential(), operator = newCredential();
  const issuerId = randomUUID();
  writePrivateJson(join(root,'operator-key.json'),operator);
  writePrivateJson(join(root,'authority.json'),{issuerId,rootKey,operatorPublicKey:operator.publicKey});
  const trust = validate('HostTrust',{schemaVersion:2,issuerId,publicKey:rootKey.publicKey});
  writePrivateJson(join(root,'host-trust.json'),trust);
  return trust;
}
export function loadAuthorityState(directory: string): AuthorityState {
  const root = checkPrivateDirectory(directory);
  if (!existsSync(join(root,'authority.json'))) throw new ControlFailure('TrustUnavailable','Initialize protected authority state with the Control Console first.');
  const value = readPrivateJson(join(root,'authority.json')) as Record<string,unknown>;
  if (!value || Object.keys(value).sort().join(',') !== 'issuerId,operatorPublicKey,rootKey') throw new ControlFailure('InvalidSchema','Invalid authority state.');
  return {issuerId:validate('Id',value.issuerId),rootKey:checkCredential(value.rootKey),operatorPublicKey:validate('PublicKey',value.operatorPublicKey)};
}
export function readHostTrust(path: string): HostTrust {
  // Public pin must be explicitly provisioned by the operator, never learned
  // from the loopback peer. It need not be private, but its integrity matters.
  const text = readFileSync(path,'utf8');
  if (Buffer.byteLength(text)>4096) throw new ControlFailure('InvalidSchema','Invalid Host trust file.');
  return validate('HostTrust',JSON.parse(text));
}
export function createClientCredential(directory: string): ClientCredential {
  const root = protectPrivateDirectory(directory), path = join(root,'client-key.json');
  if (existsSync(path)) return checkCredential(readPrivateJson(path));
  const key = newCredential(); writePrivateJson(path,key); return key;
}
export function exportTrust(directory: string, destination: string): void {
  const state=loadAuthorityState(directory);
  writeFileSync(destination,JSON.stringify({schemaVersion:2,issuerId:state.issuerId,publicKey:state.rootKey.publicKey})+'\n',{flag:'wx'});
}
