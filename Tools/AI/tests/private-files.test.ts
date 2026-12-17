import {test} from 'node:test';
import assert from 'node:assert/strict';
import {chmodSync,mkdirSync,rmdirSync,symlinkSync,writeFileSync} from 'node:fs';
import {join} from 'node:path';
import {checkPrivateDirectory,privatePermissions,protectPrivateDirectory,readPrivateJson,writePrivateJson} from '../src/private-files.js';
import {initializeAuthorityState,loadAuthorityState} from '../src/authority-state.js';
import {temporary,failure} from './helpers.js';

test('real private state ACL/mode, safe key provisioning, credential file limits and link rejection',()=>{
  const dir=temporary(),state=join(dir.root,'state');
  try{
    initializeAuthorityState(state);const before=loadAuthorityState(state);assert.equal(checkPrivateDirectory(state),state);
    assert.throws(()=>initializeAuthorityState(state),failure('StateConflict'));assert.equal(loadAuthorityState(state).issuerId,before.issuerId);
    const client=protectPrivateDirectory(join(dir.root,'client'));
    writePrivateJson(join(client,'data.json'),{test:true});assert.deepEqual(readPrivateJson(join(client,'data.json')),{test:true});
    writeFileSync(join(client,'too-large.json'),'x'.repeat(17000));privatePermissions(join(client,'too-large.json'),'Protect');assert.throws(()=>readPrivateJson(join(client,'too-large.json')),failure('InvalidSchema'));
    mkdirSync(join(dir.root,'unprotected'));if(process.platform!=='win32')chmodSync(join(dir.root,'unprotected'),0o755);assert.throws(()=>checkPrivateDirectory(join(dir.root,'unprotected')),failure('StatePermissionsUnsafe'));
    const nested=join(client,'nested');mkdirSync(nested,{mode:0o700});assert.throws(()=>checkPrivateDirectory(client),failure('StatePermissionsUnsafe'));rmdirSync(nested);
    symlinkSync(state,join(dir.root,'alias'),process.platform==='win32'?'junction':'dir');assert.throws(()=>checkPrivateDirectory(join(dir.root,'alias')),failure('PermissionDenied'));
    if(process.platform!=='win32'){chmodSync(join(client,'data.json'),0o644);assert.throws(()=>readPrivateJson(join(client,'data.json')),failure('StatePermissionsUnsafe'));}
  }finally{dir.cleanup();}
});
