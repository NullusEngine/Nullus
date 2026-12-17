// Public test key: RFC 8032 section 7.1 test 1. NEVER use it for an authority.
import {createPrivateKey,createPublicKey,sign} from 'node:crypto';
import {readFileSync,writeFileSync} from 'node:fs';
import {canonicalJson,hashJson} from '../dist/src/json.js';
import {signValue,signingBytes} from '../dist/src/signatures.js';

const seed='9d61b19deffd5a60ba844af492ec2cc44449c5697b326919703bac031cae7f60';
const privateKey=createPrivateKey({key:Buffer.from('302e020100300506032b657004220420'+seed,'hex'),format:'der',type:'pkcs8'});
const credential={schemaVersion:2,publicKey:createPublicKey(privateKey).export({format:'der',type:'spki'}).toString('base64url'),privateKey:privateKey.export({format:'der',type:'pkcs8'}).toString('base64url')};
const id=n=>`00000000-0000-4000-8000-${String(n).padStart(12,'0')}`;
const now=Date.parse('2030-01-01T00:00:00.000Z'),nonce='ab'.repeat(32),challenge='cd'.repeat(32);
const trust={schemaVersion:2,issuerId:id(1),publicKey:credential.publicKey};
const scope={projectId:'project-A',workspaceId:id(7),editorInstanceId:id(8),sessionGeneration:3,toolIds:['test_write'],resources:[{kind:'TestResource',resourceId:'resource-A'}],permissionClass:'ReversibleEdit'};
const parameters={value:1,label:'网球',nested:{b:2,a:1}};
const permitData={schemaVersion:2,permitId:id(2),issuerId:id(1),hostEpoch:id(3),grantId:id(4),principalId:id(5),taskId:id(6),scope,resource:scope.resources[0],toolId:'test_write',parametersHash:hashJson(parameters),operationId:id(9),idempotencyKey:'vector-1',connectionNonce:nonce,issuedAt:new Date(now-1000).toISOString(),expiresAt:new Date(now+9000).toISOString(),policyRevision:1,revocationSequence:1,keyId:id(10)};
const permit={...permitData,signature:signValue(credential,'permit',permitData)};
const target={schemaVersion:2,issuerId:id(1),hostEpoch:id(3),principalId:id(5),taskId:id(6),grantId:id(4),toolId:'test_write',resource:scope.resources[0],projectId:scope.projectId,workspaceId:scope.workspaceId,editorInstanceId:scope.editorInstanceId,sessionGeneration:3,connectionNonce:nonce,operationId:id(9),idempotencyKey:'vector-1'};
const snapshotData={schemaVersion:2,issuerId:id(1),hostEpoch:id(3),connectionNonce:nonce,challenge,sequence:1,policyRevision:1,issuedAt:new Date(now-1000).toISOString(),expiresAt:new Date(now+2000).toISOString(),revokedPrincipals:[],revokedGrants:[],activeKey:{keyId:id(10),publicKey:credential.publicKey}};
const signedSnapshot=data=>({...data,signature:signValue(credential,'revocations',data)});
const snapshot=signedSnapshot(snapshotData);
const base={target,parameters,permit,snapshot,now,expectedError:null};
const cases=[
  {name:'valid',...base},
  {name:'wrong_signature',...base,permit:{...permit,signature:'A'.repeat(86)},expectedError:'PermitInvalid'},
  {name:'parameters_tampered',...base,parameters:{value:2},expectedError:'PermitInvalid'},
  {name:'wrong_project',...base,target:{...target,projectId:'project-B'},expectedError:'ScopeMismatch'},
  {name:'wrong_editor',...base,target:{...target,editorInstanceId:id(88)},expectedError:'ScopeMismatch'},
  {name:'generation_changed',...base,target:{...target,sessionGeneration:4},expectedError:'ScopeMismatch'},
  {name:'expired',...base,now:now+10000,snapshot:signedSnapshot({...snapshotData,issuedAt:new Date(now+10000).toISOString(),expiresAt:new Date(now+12000).toISOString()}),expectedError:'PermitExpired'},
  {name:'revoked',...base,snapshot:signedSnapshot({...snapshotData,sequence:2,revokedGrants:[id(4)]}),expectedError:'PermissionDenied'},
  {name:'replay',...base,replay:true,expectedError:'ReplayDetected'}
];
const output={description:'Normative v2 cross-language verifier vectors. Public RFC 8032 TEST key; no production secret.',canonicalization:'RFC 8785 (I-JSON, no lone surrogates), UTF-8; prefix Nullus-AI/<domain>/v2 + LF',trust,challenge,canonicalParameters:canonicalJson(parameters),permitSigningUtf8:signingBytes('permit',permitData).toString('utf8'),rfc8032EmptyMessageSignatureHex:sign(null,Buffer.alloc(0),privateKey).toString('hex'),cases};
const path=new URL('../contracts/v2/verification-vectors.json',import.meta.url);
const text=JSON.stringify(output,null,2)+'\n';
if(process.argv.includes('--check')){if(readFileSync(path,'utf8')!==text)throw new Error('Verification vectors are stale');}else writeFileSync(path,text);
