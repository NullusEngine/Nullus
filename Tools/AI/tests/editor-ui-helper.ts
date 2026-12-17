import {execFile} from 'node:child_process';
import {join,resolve} from 'node:path';
import {fileURLToPath} from 'node:url';
import type {ChildProcessWithoutNullStreams} from 'node:child_process';
import {linuxEditorUi} from './linux-editor-process.js';

export interface EditorWindowEvidence {processId:number;action:string;responsive:boolean;window:{Handle:number;Title:string;Class:string;Thread:number;Bounds:{Left:number;Top:number;Right:number;Bottom:number}};processStartedAt:string|null;observedAt:string;cpuSeconds?:number;privateBytes?:number;residentBytes?:number;capture?:{clientWidth:number;clientHeight:number;visibleContent?:boolean;menuRegionHash:string;menuRegionSamples?:number[];menuRegion:{x:number;y:number;width:number;height:number}};}
export type UiAction='Inspect'|'Capture'|'Click'|'Escape'|'CaptureOwned'|'ClickOwned'|'EscapeOwned'|'Close'|'Discard'|'StallMain';
// Own-process acceptance driver; no production tool, Editor callback or Node
// dependency is installed by this helper.
export function editorUi(child:ChildProcessWithoutNullStreams,image:string,action:UiAction,args:string[]=[]):Promise<EditorWindowEvidence>{
  if(process.platform==='linux')return linuxEditorUi(child,action,args);
  if(!child.pid||child.exitCode!==null||child.signalCode!==null)return Promise.reject(new Error('Owned test Editor is not running.'));
  const systemRoot=process.env.SystemRoot;if(!systemRoot)throw new Error('Windows UI acceptance requires SystemRoot.');
  const script=resolve(fileURLToPath(new URL('../../../..',import.meta.url)),'Tests/Integration/EditorAutomation/windows-editor-ui.ps1');
  return new Promise((resolveResult,reject)=>execFile(join(systemRoot,'System32/WindowsPowerShell/v1.0/powershell.exe'),['-NoLogo','-NoProfile','-NonInteractive','-ExecutionPolicy','Bypass','-File',script,'-ProcessId',String(child.pid),'-ExpectedImage',image,'-Action',action,...args],{windowsHide:true,timeout:20000,maxBuffer:1024*1024},(error,stdout,stderr)=>{
    if(error){reject(new Error('Owned Editor UI check failed: '+stderr.slice(-2000)));return;}
    try{resolveResult(JSON.parse(stdout.trim()) as EditorWindowEvidence);}catch{reject(new Error('Invalid owned Editor UI evidence.'));}
  }));
}
