import {test} from 'node:test';
import assert from 'node:assert/strict';
import {createServer,createConnection,type Socket} from 'node:net';
import {execFile} from 'node:child_process';
import {promisify} from 'node:util';
import {join} from 'node:path';
import {randomUUID} from 'node:crypto';
import {attestEditorPeer} from '../src/peer-attestation.js';
import {validate} from '../src/validation.js';
import {failure,packageRoot} from './helpers.js';

// Exercise the installed OS helper against a real socket owned by this Node
// fixture. This is peer evidence only and never advertises an Editor instance.
test('OS peer evidence verifies the real socket owner and rejects process/PID/image forgery',async()=>{
  let accepted:Socket|undefined;
  const server=createServer();
  await new Promise<void>((resolve,reject)=>{server.once('error',reject);server.listen(0,'127.0.0.1',resolve);});
  const address=server.address();assert.ok(address&&typeof address!=='string');
  const incoming=new Promise<Socket>(resolve=>server.once('connection',resolve));
  const client=createConnection({host:'127.0.0.1',port:address.port});
  client.on('error',()=>{});
  try{
    accepted=await incoming;
    const windows=process.platform==='win32',systemRoot=process.env.SystemRoot;
    if(windows)assert.ok(systemRoot&&/^[A-Za-z]:\\Windows$/i.test(systemRoot));
    const binary=windows?join(systemRoot!,'System32/WindowsPowerShell/v1.0/powershell.exe'):join(packageRoot,'native/bin',process.platform+'-'+process.arch,'nullus-editor-peer');
    const args=windows?['-NoLogo','-NoProfile','-NonInteractive','-ExecutionPolicy','Bypass','-File',join(packageRoot,'scripts/attest-editor.ps1'),'-ClientPort',String(accepted.remotePort),'-HostPort',String(accepted.localPort),'-ExpectedPid',String(process.pid)]:[String(process.pid),String(accepted.remotePort),String(accepted.localPort)];
    const env:NodeJS.ProcessEnv={LANG:'C',LC_ALL:'C',TZ:'UTC'};
    if(windows)for(const key of ['SystemRoot','WINDIR','TEMP','TMP'])if(process.env[key])env[key]=process.env[key];
    const {stdout}=await promisify(execFile)(binary,args,{env,timeout:8000,maxBuffer:4096,windowsHide:true});
    const proof=JSON.parse(stdout);
    if(!windows)assert.equal(proof.schemaVersion,2);
    const identity=validate('EditorIdentityV2',{schemaVersion:2,instanceId:randomUUID(),sessionGeneration:1,projectId:'peer-evidence-test',workspaceId:null,buildId:null,buildVerification:'Unverified',processId:process.pid,processStartedAt:proof.processStartedAt,...(!windows?{processStartToken:proof.processStartToken}:{}),imageHash:proof.imageHash,capabilityVersion:{major:1,minor:0},bridgeProtocolVersion:{major:2,minor:0},launchNonce:'a'.repeat(64)});
    await attestEditorPeer(accepted,identity);
    const shifted={...identity,processStartedAt:new Date(Date.parse(identity.processStartedAt)+1000).toISOString()};
    if(process.platform==='linux')await attestEditorPeer(accepted,shifted);
    else await assert.rejects(()=>attestEditorPeer(accepted!,shifted),failure('PeerUnverified'));
    if(!windows){
      const wrongToken=identity.processStartToken!.slice(0,-1)+(identity.processStartToken!.endsWith('0')?'1':'0');
      await assert.rejects(()=>attestEditorPeer(accepted!,{...identity,processStartToken:wrongToken}),failure('PeerUnverified'));
      const missing={...identity};delete missing.processStartToken;
      await assert.rejects(()=>attestEditorPeer(accepted!,missing),failure('PeerUnverified'));
    }
    await assert.rejects(()=>attestEditorPeer(accepted!,{...identity,processId:2147483647}),failure('PeerUnverified'));
    await assert.rejects(()=>attestEditorPeer(accepted!,{...identity,imageHash:'sha256:'+'0'.repeat(64)}),failure('PeerUnverified'));
  }finally{
    accepted?.destroy();client.destroy();
    await new Promise<void>(resolve=>server.close(()=>resolve()));
  }
});
