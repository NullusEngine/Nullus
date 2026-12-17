// Explicit trusted developer validation, not a Host/Agent execution capability.
// Builds only Tests/Integration/EditorAutomation and the fixed native peer helper.
import {spawnSync} from 'node:child_process';
import {createHash,randomUUID} from 'node:crypto';
import {existsSync,lstatSync,mkdirSync,readFileSync,readdirSync,writeFileSync} from 'node:fs';
import {dirname,join,resolve} from 'node:path';
import {fileURLToPath,pathToFileURL} from 'node:url';

const packageRoot=fileURLToPath(new URL('..',import.meta.url));
const digest=path=>createHash('sha256').update(readFileSync(path)).digest('hex');
function argumentsOf(args){
  const result={};
  for(let i=0;i<args.length;i+=2){
    const flag=args[i],value=args[i+1];
    if(!['--repo-root','--native-build-dir','--output-dir'].includes(flag)||!value||value.startsWith('--')||result[flag])throw new Error('InvalidArguments');
    result[flag]=value;
  }
  return result;
}
function environment(){
  const allowed=new Set(['PATH','SYSTEMROOT','WINDIR','TEMP','TMP','TMPDIR','HOME','USERPROFILE','APPDATA','LOCALAPPDATA','LANG','LC_ALL','TZ','INCLUDE','LIB','LIBPATH','VCINSTALLDIR','VCTOOLSINSTALLDIR','WINDOWSSDKDIR','WINDOWSSDKVERSION','CC','CXX','CMAKE_PREFIX_PATH','OPENSSL_ROOT_DIR','LD_LIBRARY_PATH','DYLD_LIBRARY_PATH','SDKROOT','DEVELOPER_DIR','MACOSX_DEPLOYMENT_TARGET']);
  const env={},seen=new Set();
  for(const[key,value]of Object.entries(process.env)){
    const upper=key.toUpperCase(),canonical=process.platform==='win32'?upper:key;
    if(allowed.has(upper)&&!seen.has(canonical)){env[key]=value;seen.add(canonical);}
  }
  return env;
}
function sourceDigest(repoRoot){
  const files=[];
  function visit(path,label){
    if(!existsSync(path))throw new Error('MissingValidationSource');
    const info=lstatSync(path);if(info.isSymbolicLink())throw new Error('ValidationSourceLink');
    if(info.isDirectory())for(const name of readdirSync(path).sort()){
      if(!['bin','node_modules','dist','.state','.native-build','__pycache__','.pytest_cache','.git'].includes(name))visit(join(path,name),label+'/'+name);
    }
    else if(info.isFile())files.push([label,digest(path)]);
  }
  for(const part of ['contracts','src','tests','scripts','native','package.json','package-lock.json','tsconfig.json'])visit(join(packageRoot,part),'Tools/AI/'+part);
  for(const part of ['Tests/Integration/EditorAutomation','Project/Editor/Automation','ThirdParty/monocypher','ThirdParty/Json/json.hpp'])visit(join(repoRoot,part),part);
  return createHash('sha256').update(JSON.stringify(files)).digest('hex');
}
async function main(){
  const options=argumentsOf(process.argv.slice(2)),repoRoot=resolve(options['--repo-root']??join(packageRoot,'../..'));
  const runId=randomUUID(),output=resolve(options['--output-dir']??join(repoRoot,'tmp/ai-platform-validation',runId));
  if(existsSync(output)&&(lstatSync(output).isSymbolicLink()||readdirSync(output).length))throw new Error('FreshOutputDirectoryRequired');
  mkdirSync(output,{recursive:true,mode:0o700});
  const manifest=JSON.parse(readFileSync(join(packageRoot,'package.json'),'utf8'));
  const report={schemaVersion:1,kind:'NullusNativePlatformValidation',runId,componentVersion:manifest.version,platform:process.platform,arch:process.arch,status:'Running',startedAt:new Date().toISOString(),runtime:{node:process.versions.node},stages:[],tests:null,vectors:null,binaries:[],sourceDigest:null,editorAcceptance:{status:'NotRun',reason:'Native transport fixtures are not a GUI Editor.'}};
  const save=()=>writeFileSync(join(output,'summary.json'),JSON.stringify(report,null,2)+'\n',{mode:0o600});save();
  const env=environment();
  function stage(id,command,args,cwd=packageRoot,stageEnv=env){
    const record={id,status:'Running',startedAt:new Date().toISOString(),durationMs:0,exitCode:null};report.stages.push(record);save();
    process.stderr.write('[validation] '+id+'\n');const start=performance.now();
    const result=spawnSync(command,args,{cwd,env:stageEnv,encoding:'utf8',windowsHide:true,shell:false,timeout:20*60*1000,maxBuffer:16*1024*1024});
    record.durationMs=Math.round(performance.now()-start);record.exitCode=result.status;record.status=result.status===0?'Passed':'Failed';save();
    if(result.status!==0){
      // Test diagnostics may contain sensitive assertion values. Only the
      // reporter's approved location/outcome records become artifacts.
      if(id!=='tests')process.stderr.write((result.stdout??'')+(result.stderr??''));
      throw new Error('ValidationStageFailed');
    }
    return result.stdout??'';
  }
  try{
    if(process.versions.node!==manifest.engines.node||!['win32','linux','darwin'].includes(process.platform))throw new Error('UnsupportedRuntime');
    const fallback=join(dirname(process.execPath),process.platform==='win32'?'node_modules/npm/bin/npm-cli.js':'../lib/node_modules/npm/bin/npm-cli.js');
    const npmCli=process.env.npm_execpath??fallback;
    if(!existsSync(npmCli))throw new Error('RunViaNpm');
    const npm=stage('npm-version',process.execPath,[npmCli,'--version']).trim();
    report.runtime.npm=npm;if(npm!==manifest.engines.npm)throw new Error('UnsupportedNpm');
    for(const name of ['typescript','@modelcontextprotocol/sdk']){
      const installed=JSON.parse(readFileSync(join(packageRoot,'node_modules',name,'package.json'),'utf8')).version;
      const pinned=manifest.dependencies?.[name]??manifest.devDependencies?.[name];
      if(installed!==pinned)throw new Error('DependencyVersionMismatch');report.runtime[name]=installed;
    }
    report.sourceDigest=sourceDigest(repoRoot);save();
    const build=resolve(options['--native-build-dir']??join(repoRoot,'tmp/ai-p102-cpp-tests'));
    stage('native-configure','cmake',['-S',join(repoRoot,'Tests/Integration/EditorAutomation'),'-B',build,'-DCMAKE_BUILD_TYPE=Release']);
    const cache=readFileSync(join(build,'CMakeCache.txt'),'utf8'),visualStudio=/CMAKE_GENERATOR:INTERNAL=Visual Studio/.test(cache);
    stage('native-build','cmake',['--build',build,'--config','Release','--parallel','1',...(visualStudio?['--','/nr:false']:[])]);
    stage('vectors','ctest',['--test-dir',build,'-C','Release','--output-on-failure','--no-tests=error']);
    report.vectors={status:'Passed',count:JSON.parse(readFileSync(join(packageRoot,'contracts/v2/verification-vectors.json'),'utf8')).cases.length};save();
    stage('native-peer',process.execPath,[join(packageRoot,'scripts/build-native-peer.mjs')]);
    stage('generated-contracts',process.execPath,[join(packageRoot,'scripts/generate-contracts.mjs'),'--check']);
    stage('typescript',process.execPath,[join(packageRoot,'node_modules/typescript/bin/tsc'),'-p',join(packageRoot,'tsconfig.json')]);
    const binaryDir=visualStudio?join(build,'Release'):build,extension=process.platform==='win32'?'.exe':'';
    const testEnv={...env,NULLUS_CPP_AUTH_PROBE:join(binaryDir,'NullusAutomationProbe'+extension),NULLUS_CPP_BRIDGE_PROBE:join(binaryDir,'NullusBridgeTransportProbe'+extension)};
    const binaries=[testEnv.NULLUS_CPP_AUTH_PROBE,testEnv.NULLUS_CPP_BRIDGE_PROBE];
    if(process.platform!=='win32')binaries.push(join(packageRoot,'native/bin',process.platform+'-'+process.arch,'nullus-editor-peer'));
    report.binaries=binaries.map(path=>({name:path.replaceAll('\\','/').split('/').at(-1),sha256:digest(path)}));save();
    const tests=readdirSync(join(packageRoot,'dist/tests')).filter(name=>name.endsWith('.test.js')).sort().map(name=>join(packageRoot,'dist/tests',name));
    if(!tests.length)throw new Error('MissingTests');
    let failure;
    try{stage('tests',process.execPath,['--test','--test-concurrency=1','--test-reporter='+pathToFileURL(join(packageRoot,'scripts/validation-reporter.mjs')).href,'--test-reporter-destination='+join(output,'test-results.jsonl'),...tests],packageRoot,testEnv);}
    catch(error){failure=error;}
    const results=readFileSync(join(output,'test-results.jsonl'),'utf8').trim().split('\n').filter(Boolean).map(line=>JSON.parse(line));
    report.tests=results.findLast(value=>value.type==='summary')??null;
    if(failure)throw failure;
    if(!report.tests?.success||report.tests.total===0||report.tests.failed||report.tests.cancelled||report.tests.skipped||report.tests.todo)throw new Error('IncompleteValidation');
    report.sourceDigestAfter=sourceDigest(repoRoot);
    if(report.sourceDigestAfter!==report.sourceDigest)throw new Error('SourceChangedDuringValidation');
    const {PROTOCOL}=await import(pathToFileURL(join(packageRoot,'dist/src/version.js')).href);report.protocol=PROTOCOL;
    report.status='Passed';
  }catch(error){
    report.status='Failed';
    const allowed=['UnsupportedRuntime','RunViaNpm','UnsupportedNpm','DependencyVersionMismatch','ValidationStageFailed','MissingValidationSource','ValidationSourceLink','MissingTests','IncompleteValidation','SourceChangedDuringValidation'];
    report.failure=allowed.includes(error.message)?error.message:'ValidationFailed';process.exitCode=1;
  }finally{
    report.completedAt=new Date().toISOString();save();process.stdout.write(JSON.stringify({report:join(output,'summary.json'),status:report.status,tests:report.tests})+'\n');
  }
}
main().catch(()=>{process.stderr.write('Validation could not start: invalid arguments or nonempty output directory.\n');process.exitCode=1;});
