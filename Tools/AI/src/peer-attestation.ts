import {execFile} from 'node:child_process';
import {fileURLToPath} from 'node:url';
import {join} from 'node:path';
import {lstat} from 'node:fs/promises';
import type {Socket} from 'node:net';
import type {EditorIdentityV2} from './contracts.generated.js';
import {ControlFailure} from './errors.js';

export type PeerAttestor=(socket:Socket,identity:EditorIdentityV2)=>Promise<void>;
/** Fixed OS query; never an Agent-selectable command. Same-account malicious
 * tampering remains outside the logical identity guarantee. */
export const attestEditorPeer:PeerAttestor=async(socket,identity)=>{
  let executable:string,args:string[];const env:NodeJS.ProcessEnv={LANG:'C',LC_ALL:'C',TZ:'UTC'};
  if(process.platform==='win32'){
    const systemRoot=process.env.SystemRoot;if(!systemRoot||!/^[A-Za-z]:\\Windows$/i.test(systemRoot))throw new ControlFailure('PeerUnverified','Trusted Windows helper location is unavailable.');
    executable=join(systemRoot,'System32','WindowsPowerShell','v1.0','powershell.exe');
    const script=fileURLToPath(new URL('../../scripts/attest-editor.ps1',import.meta.url));
    args=['-NoLogo','-NoProfile','-NonInteractive','-ExecutionPolicy','Bypass','-File',script,'-ClientPort',String(socket.remotePort),'-HostPort',String(socket.localPort),'-ExpectedPid',String(identity.processId)];
    for(const key of ['SystemRoot','WINDIR','TEMP','TMP'])if(process.env[key])env[key]=process.env[key];
  }else if(process.platform==='linux'||process.platform==='darwin'){
    executable=fileURLToPath(new URL(`../../native/bin/${process.platform}-${process.arch}/nullus-editor-peer`,import.meta.url));
    try{const info=await lstat(executable);if(!info.isFile()||info.isSymbolicLink()||(info.mode&0o6022)!==0||![0,process.getuid?.()].includes(info.uid))throw new Error('Unsafe helper');}
    catch{throw new ControlFailure('PeerUnverified','Install the protected native peer helper with npm run build:peer before enabling this platform.');}
    args=[String(identity.processId),String(socket.remotePort),String(socket.localPort)];
  }else throw new ControlFailure('PeerUnverified','No process attestation backend is available on this platform.');
  await new Promise<void>((resolve,reject)=>execFile(executable,args,{env,timeout:8000,windowsHide:true,maxBuffer:4096},(error,stdout)=>{
    try{
      if(error)throw error;const actual=JSON.parse(stdout) as {schemaVersion?:number;processId:number;processStartedAt:string;processStartToken?:string;imageHash:string};
      const unix=process.platform!=='win32',expected=unix?'imageHash,processId,processStartToken,processStartedAt,schemaVersion':'imageHash,processId,processStartedAt';
      if(!actual||typeof actual!=='object'||Object.keys(actual).sort().join(',')!==expected||(unix&&actual.schemaVersion!==2))throw new Error('Invalid native proof');
      // Linux btime is wall-clock derived and can move by a second during NTP
      // correction. Require exact boot-ID/start-ticks evidence, never a UTC
      // tolerance window. Windows/macOS retain exact native UTC verification.
      if(actual.processId!==identity.processId||actual.imageHash!==identity.imageHash||
        (unix&&(!actual.processStartToken||actual.processStartToken!==identity.processStartToken))||
        (process.platform!=='linux'&&actual.processStartedAt!==identity.processStartedAt))throw new Error('peer mismatch');resolve();
    }catch{reject(new ControlFailure('PeerUnverified','Editor socket owner, process start or executable hash did not verify.'));}
  }));
};
