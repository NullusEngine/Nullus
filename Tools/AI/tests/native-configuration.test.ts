import {test} from 'node:test';
import assert from 'node:assert/strict';
import {spawnSync} from 'node:child_process';
import {chmodSync,symlinkSync,writeFileSync} from 'node:fs';
import {resolve,join} from 'node:path';
import {randomUUID} from 'node:crypto';
import {newCredential} from '../src/signatures.js';
import {writePrivateJson} from '../src/private-files.js';
import {temporary} from './helpers.js';

const probe=process.env.NULLUS_CPP_AUTH_PROBE??resolve(process.platform==='win32'?'../../tmp/ai-p102-cpp-tests/Release/NullusAutomationProbe.exe':'../../tmp/ai-p102-cpp-tests/NullusAutomationProbe');
function check(path:string):any{const result=spawnSync(probe,[],{input:JSON.stringify({command:'configuration',path})+'\n',encoding:'utf8',timeout:10000,windowsHide:true});assert.equal(result.status,0,result.stderr);return JSON.parse(result.stdout);}
test('native configuration validates private input without returning credentials',()=>{
  const directory=temporary(),key=newCredential(),trust={schemaVersion:2,issuerId:randomUUID(),publicKey:newCredential().publicKey};
  const config={schemaVersion:2,port:47171,trust,credential:key};
  try{
    const valid=join(directory.root,'valid.json');writePrivateJson(valid,config);const result=check(valid);assert.deepEqual(result,{ok:true,port:47171});assert.equal(JSON.stringify(result).includes(key.privateKey),false);
    for(const [name,value]of [['zero',0],['large',65536],['float',12.5],['string','47171']] as const){const path=join(directory.root,name+'.json');writePrivateJson(path,{...config,port:value});assert.deepEqual(check(path),{ok:false,code:'InvalidSchema'});}
    const unknown=join(directory.root,'extra.json');writePrivateJson(unknown,{...config,approved:true});assert.deepEqual(check(unknown),{ok:false,code:'InvalidSchema'});
    const version=join(directory.root,'version.json');writePrivateJson(version,{...config,schemaVersion:3});assert.deepEqual(check(version),{ok:false,code:'ComponentIncompatible'});
    const mismatch=join(directory.root,'key.json');writePrivateJson(mismatch,{...config,credential:{...key,publicKey:newCredential().publicKey}});assert.deepEqual(check(mismatch),{ok:false,code:'AuthenticationFailed'});
    const unsafe=join(directory.root,'unsafe.json');writeFileSync(unsafe,JSON.stringify(config));if(process.platform!=='win32')chmodSync(unsafe,0o644);
    assert.deepEqual(check(unsafe),{ok:false,code:'StatePermissionsUnsafe'});
    if(process.platform!=='win32'){
      const alias=join(directory.root,'alias.json');symlinkSync(valid,alias);assert.deepEqual(check(alias),{ok:false,code:'StatePermissionsUnsafe'});
    }
  }finally{directory.cleanup();}
});
