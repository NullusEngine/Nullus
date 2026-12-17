import {spawn,type ChildProcessWithoutNullStreams} from 'node:child_process';
import {randomUUID} from 'node:crypto';
import {join} from 'node:path';
import type {EditorWindowEvidence,UiAction} from './editor-ui-helper.js';

interface Session {
  ready:Promise<void>;
  pending:Map<string,{resolve:(evidence:EditorWindowEvidence)=>void;reject:(error:Error)=>void;timer:NodeJS.Timeout}>;
  editorPid:number|undefined;
  request:(action:string,args:Record<string,string>)=>Promise<EditorWindowEvidence>;
}
const sessions=new WeakMap<ChildProcessWithoutNullStreams,Session>();

/** Test-only parent launcher. The Editor itself has no Python/Node dependency.
 * Parent ptrace can stop one owned thread without relaxing the OS policy. */
export function launchLinuxEditor(editor:string,project:string,cwd:string,env:NodeJS.ProcessEnv,repository:string):ChildProcessWithoutNullStreams {
  // GTK helpers otherwise prefer WSLg's default Wayland socket even with an
  // Xvfb DISPLAY. Keep the entire owned process tree on the private X11 display.
  const child=spawn('/usr/bin/python3',[join(repository,'Tests/Integration/EditorAutomation/linux-editor-ui.py'),'--editor',editor,'--project',project,'--cwd',cwd,'--evidence-root',join(repository,'tmp')],{cwd,env:{...env,GDK_BACKEND:'x11',XDG_SESSION_TYPE:'x11'},stdio:'pipe'});
  let readyResolve:()=>void,readyReject:(error:Error)=>void;
  const ready=new Promise<void>((resolve,reject)=>{readyResolve=resolve;readyReject=reject;});
  // A launch error is also observed through the child's real exit status.
  void ready.catch(()=>{});
  const session:Session={ready,pending:new Map(),editorPid:undefined,request:async(action,args)=>{
    await ready;const requestId=randomUUID();
    return new Promise((resolve,reject)=>{
      const timer=setTimeout(()=>{session.pending.delete(requestId);reject(new Error('Owned Linux UI request timed out.'));},20000);
      session.pending.set(requestId,{resolve,reject,timer});
      child.stdin.write(JSON.stringify({requestId,action,args})+'\n');
    });
  }};
  sessions.set(child,session);
  Object.defineProperty(child,'pid',{get:()=>session.editorPid});
  child.stdin.on('error',error=>{
    readyReject(error);
    for(const request of session.pending.values()){clearTimeout(request.timer);request.reject(error);}session.pending.clear();
  });
  child.stdout.setEncoding('utf8');
  let buffer='';
  child.stdout.on('data',chunk=>{
    buffer+=String(chunk);
    if(buffer.length>65536){child.stdin.destroy();readyReject(new Error('Oversized owned UI response.'));return;}
    while(buffer.includes('\n')){
      const at=buffer.indexOf('\n'),line=buffer.slice(0,at);buffer=buffer.slice(at+1);
      try{
        const message=JSON.parse(line);
        if(message.event==='ready'){
          if(!Number.isSafeInteger(message.processId)||message.processId<=0||session.editorPid!==undefined)throw new Error('Invalid owned child identity.');
          session.editorPid=message.processId;readyResolve();continue;
        }
        const request=session.pending.get(message.requestId);if(!request)continue;
        clearTimeout(request.timer);session.pending.delete(message.requestId);
        if(message.ok===true)request.resolve(message.result);else request.reject(new Error('Owned Linux UI check failed: '+String(message.error)));
      }catch{readyReject(new Error('Invalid owned UI response.'));}
    }
  });
  child.once('error',error=>readyReject(error));
  child.once('exit',()=>{
    const error=new Error('Owned Linux Editor session exited.');readyReject(error);
    for(const request of session.pending.values()){clearTimeout(request.timer);request.reject(error);}session.pending.clear();
  });
  child.kill=signal=>{
    if(signal!=='SIGKILL'&&signal!==undefined)throw new Error('Only explicit owned-child crash/cleanup is supported.');
    if(child.exitCode!==null||child.signalCode!==null)return false;
    void session.request('Kill',{}).catch(()=>child.stdin.destroy());return true;
  };
  return child;
}
export function linuxEditorUi(child:ChildProcessWithoutNullStreams,action:UiAction,args:string[]):Promise<EditorWindowEvidence>{
  const session=sessions.get(child);if(!session)return Promise.reject(new Error('Editor was not launched by this acceptance driver.'));
  const parameters:Record<string,string>={};
  for(let i=0;i<args.length;i+=2){if(!args[i]?.startsWith('-')||args[i+1]===undefined)throw new Error('Invalid UI arguments.');parameters[args[i]!.slice(1)]=args[i+1]!;}
  return session.request(action,parameters);
}
