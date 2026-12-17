import {test} from 'node:test';
import assert from 'node:assert/strict';
import {readFileSync} from 'node:fs';
import {createPublicKey,verify} from 'node:crypto';
import {EditorGrantVerifier} from '../src/editor-grant-verifier.js';
import {validate} from '../src/validation.js';
import {failure} from './helpers.js';

test('normative cross-language vectors cover Ed25519, tampering, project/Editor/generation, expiry, revocation and replay',()=>{
  const vectors=JSON.parse(readFileSync(new URL('../../contracts/v2/verification-vectors.json',import.meta.url),'utf8'));
  const trust=validate('HostTrust',vectors.trust);
  assert.equal(vectors.rfc8032EmptyMessageSignatureHex,'e5564300c360ac729086e2cc806e828a84877f1eb8e5d974d873e065224901555fb8821590a33bacc61e39701cf9b46bd25bf5f0595bbe24655141438e7a100b');
  assert.equal(verify(null,Buffer.alloc(0),createPublicKey({key:Buffer.from(trust.publicKey,'base64url'),format:'der',type:'spki'}),Buffer.from(vectors.rfc8032EmptyMessageSignatureHex,'hex')),true);
  for(const item of vectors.cases){
    const target=validate('VerificationTarget',item.target),verifier=new EditorGrantVerifier(trust,target,()=>item.now);
    verifier.applyRevocation(item.snapshot,vectors.challenge);
    const call=()=>verifier.verifyInvocation(item.permit,item.parameters);
    if(item.replay){call();assert.throws(call,failure(item.expectedError),item.name);}
    else if(item.expectedError)assert.throws(call,failure(item.expectedError),item.name);else call();
  }
});
