/** Real X11 + parent ptrace driver check. This is not Editor acceptance. */
import assert from 'node:assert/strict';
import {resolve,join} from 'node:path';
import {mkdtempSync} from 'node:fs';
import {spawn} from 'node:child_process';
import {launchLinuxEditor} from './linux-editor-process.js';
import {editorUi} from './editor-ui-helper.js';
import {exitOf} from './helpers.js';

assert.equal(process.platform,'linux');
const repository=resolve(process.env.NULLUS_AI_TEST_REPO_ROOT??'../..');
const executable=resolve(process.env.NULLUS_X11_UI_PROBE??join(repository,'tmp/ai-p102-cpp-tests/NullusX11UiProbe'));
const root=mkdtempSync(join(repository,'tmp/ai-p102-ui-driver-'));
const env:NodeJS.ProcessEnv={GDK_BACKEND:'x11',XDG_SESSION_TYPE:'x11'};
for(const key of ['DISPLAY','XAUTHORITY','XDG_RUNTIME_DIR','DBUS_SESSION_BUS_ADDRESS','LD_LIBRARY_PATH','PATH','LANG','LC_ALL'])if(process.env[key])env[key]=process.env[key];
const child=launchLinuxEditor(executable,join(root,'not-an-editor-project'),resolve(executable,'..'),env,repository);
let stderr='';child.stderr.on('data',b=>{stderr+=String(b);});
const pause=(ms:number)=>new Promise(resolve=>setTimeout(resolve,ms));
async function until<T>(work:()=>Promise<T>,accept:(v:T)=>boolean,timeout=10000):Promise<T>{
  const end=Date.now()+timeout;let last:unknown;
  while(Date.now()<end){try{const value=await work();if(accept(value))return value;}catch(error){last=error;}await pause(50);}
  throw new Error('UI driver check timed out: '+String(last)+'; '+stderr.slice(-1000));
}
try{
  const refused=launchLinuxEditor(executable,join(root,'not-an-editor-project'),resolve(executable,'..'),{...env,DISPLAY:':0'},repository);
  refused.stderr.resume();assert.equal((await exitOf(refused)).code,1);assert.equal(refused.pid,undefined,'Shared desktop refusal must happen before an Editor child starts.');
  const inspected=await until(()=>editorUi(child,executable,'Inspect'),v=>v.responsive);
  assert.ok(inspected.window.Title.includes('ControlledUiProbe_NotEditor'));
  const initial=await editorUi(child,executable,'CaptureOwned',['-Output',join(root,'before.png')]);
  assert.equal(initial.capture!.visibleContent,true);
  await assert.rejects(()=>editorUi(child,executable,'CaptureOwned',['-Output','/tmp/nullus-forbidden-capture.png']),/outside validation evidence root/);
  await assert.rejects(()=>editorUi(child,executable,'Discard'),/No supported owned save dialog/);
  const unrelatedDialog=spawn('/usr/bin/zenity',['--question','--switch','--extra-button=Cancel','--extra-button=No','--extra-button=Yes',
    '--title','Unsaved Scene Changes','--width=300','--height=0','--no-markup','--text',
    'The current scene has unsaved changes.\n\nDo you want to save them before continuing?','--icon-name=dialog-question'],
    {env:{...env,NO_AT_BRIDGE:'1'},stdio:'pipe'});
  unrelatedDialog.stderr.resume();
  try{
    await pause(500);assert.equal(unrelatedDialog.exitCode,null,'The unrelated dialog must be live for this negative check.');
    await assert.rejects(()=>editorUi(child,executable,'Discard'),/No supported owned save dialog/);
    assert.equal(unrelatedDialog.exitCode,null,'Unrelated dialog must not receive the discard action.');
  }finally{if(unrelatedDialog.exitCode===null)unrelatedDialog.kill('SIGTERM');await exitOf(unrelatedDialog);}
  await editorUi(child,executable,'ClickOwned',['-X','20','-Y','12']);
  const opened=await until(()=>editorUi(child,executable,'CaptureOwned',['-Output',join(root,'menu.png')]),v=>v.capture!.menuRegionHash!==initial.capture!.menuRegionHash);
  await editorUi(child,executable,'ClickOwned',['-X','1200','-Y','12']);
  const closed=await until(()=>editorUi(child,executable,'CaptureOwned',['-Output',join(root,'after.png')]),v=>v.capture!.menuRegionHash===initial.capture!.menuRegionHash);
  assert.equal(closed.capture!.menuRegionHash,initial.capture!.menuRegionHash);
  assert.notEqual(opened.capture!.menuRegionHash,initial.capture!.menuRegionHash);
  const countBefore=(stderr.match(/controlled-ui-worker:/g)??[]).length;
  await editorUi(child,executable,'StallMain',['-DurationMs','700']);
  const countAfter=(stderr.match(/controlled-ui-worker:/g)??[]).length;
  assert.ok(countAfter-countBefore>=4,'Suspending the owned main thread must leave its worker running.');
  assert.equal((await editorUi(child,executable,'Inspect')).responsive,true);
  await editorUi(child,executable,'Close');assert.equal((await exitOf(child)).code,0);
  const confirmation=launchLinuxEditor(executable,join(root,'not-an-editor-project'),resolve(executable,'..'),{...env,NULLUS_UI_PROBE_SAVE_DIALOG:'1'},repository);
  confirmation.stderr.on('data',b=>{stderr+=String(b);});
  try{
    await until(()=>editorUi(confirmation,executable,'Inspect'),v=>v.responsive);
    await editorUi(confirmation,executable,'Close');
    await until(()=>editorUi(confirmation,executable,'Discard'),v=>v.action==='Discard',15000);
    assert.equal((await exitOf(confirmation)).code,0,'Owned dialog must receive No and allow clean exit.');
  }finally{if(confirmation.exitCode===null&&confirmation.signalCode===null)confirmation.kill('SIGKILL');await exitOf(confirmation);}
  console.log(JSON.stringify({status:'Passed',kind:'ControlledUiProbe_NotEditor',checks:['shared desktop refused before launch','owned window','X11 ping','capture path escape denied','missing dialog input denied','same-title unrelated dialog denied','menu region','main-thread-only ptrace','worker continues','normal close','owned save dialog with hidden parent'],evidence:root}));
}finally{
  if(child.exitCode===null&&child.signalCode===null)child.kill('SIGKILL');await exitOf(child);
}
