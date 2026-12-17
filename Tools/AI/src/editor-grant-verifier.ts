import type { HostTrust, InvocationPermit, JsonValue, RevocationSnapshot, VerificationTarget } from './contracts.generated.js';
import { verifyRoot, verifyValue, unsigned } from './signatures.js';
import { canonicalJson, hashJson } from './json.js';
import { validate } from './validation.js';
import { ControlFailure } from './errors.js';

/** Reference verifier for future C++ port; NOT an Editor Bridge. Requires fresh
 * challenged status from an authenticated Host. An offline status is only a 3s
 * lease, never a claim of instantaneous global revocation. */
export class EditorGrantVerifier {
  private snapshot: RevocationSnapshot | undefined;
  private readonly consumed = new Set<string>();
  constructor(private readonly trust:HostTrust,private readonly target:VerificationTarget,private readonly clock:()=>number=Date.now) { validate('HostTrust',trust);validate('VerificationTarget',target); }
  applyRevocation(input:unknown,expectedChallenge:string):void {
    const snapshot=validate('RevocationSnapshot',input); verifyRoot(this.trust,'revocations',snapshot);
    if (snapshot.issuerId!==this.trust.issuerId || snapshot.hostEpoch!==this.target.hostEpoch || snapshot.connectionNonce!==this.target.connectionNonce || snapshot.challenge!==expectedChallenge || Date.parse(snapshot.issuedAt)>this.clock() || Date.parse(snapshot.expiresAt)<=this.clock() || Date.parse(snapshot.expiresAt)-Date.parse(snapshot.issuedAt)>3000 || (this.snapshot && snapshot.sequence<this.snapshot.sequence)) throw new ControlFailure('PermitInvalid','Invalid or stale revocation status.');
    this.snapshot=snapshot;
  }
  verifyInvocation(input:unknown,parameters:JsonValue):InvocationPermit {
    const permit=validate('InvocationPermit',input),status=this.snapshot,target=this.target;
    if (!status || Date.parse(status.expiresAt)<=this.clock()) throw new ControlFailure('PermitInvalid','Fresh challenged authorization status is required.');
    if (!verifyValue(status.activeKey.publicKey,'permit',unsigned(permit),permit.signature) || permit.keyId!==status.activeKey.keyId) throw new ControlFailure('PermitInvalid','Permit signature/key is invalid.');
    if (Date.parse(permit.expiresAt)<=this.clock()) throw new ControlFailure('PermitExpired','Permit expired.');
    if (Date.parse(permit.issuedAt)>this.clock() || Date.parse(permit.expiresAt)-Date.parse(permit.issuedAt)>10000) throw new ControlFailure('PermitInvalid','Invalid permit time window.');
    if (permit.revocationSequence!==status.sequence || permit.policyRevision!==status.policyRevision || status.revokedPrincipals.includes(permit.principalId) || status.revokedGrants.includes(permit.grantId)) throw new ControlFailure('PermissionDenied','Authorization was revoked or policy changed.');
    for (const key of ['issuerId','hostEpoch','principalId','taskId','grantId','toolId','connectionNonce','operationId','idempotencyKey'] as const)
      if (permit[key]!==target[key]) throw new ControlFailure('ScopeMismatch','Permit does not match the expected invocation identity.');
    if (canonicalJson(permit.resource)!==canonicalJson(target.resource) || !permit.scope.resources.some(resource=>canonicalJson(resource)===canonicalJson(target.resource)) || !permit.scope.toolIds.includes(target.toolId) || ['projectId','workspaceId','editorInstanceId','sessionGeneration'].some(key=>permit.scope[key as keyof typeof permit.scope]!==target[key as keyof VerificationTarget])) throw new ControlFailure('ScopeMismatch','Permit resource/project/Editor scope mismatch.');
    if (hashJson(parameters)!==permit.parametersHash) throw new ControlFailure('PermitInvalid','Permit parameters changed.');
    if (this.consumed.has(permit.permitId) || this.consumed.has(permit.operationId)) throw new ControlFailure('ReplayDetected','Invocation has already been accepted.');
    if (this.consumed.size>=2048) throw new ControlFailure('HostBusy','Verifier replay budget exhausted; renew the Gateway session.');
    this.consumed.add(permit.permitId);this.consumed.add(permit.operationId);return permit;
  }
}
