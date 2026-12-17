// Explicit trusted developer build. The Control Host never invokes CMake.
import {spawnSync} from 'node:child_process';
import {fileURLToPath} from 'node:url';
import {mkdirSync,copyFileSync,chmodSync,renameSync,unlinkSync,constants} from 'node:fs';
import {randomUUID} from 'node:crypto';
import {join} from 'node:path';
if(process.platform==='win32'){process.stdout.write('Windows uses the fixed OS attestation helper; no native build is required.\n');process.exit(0);}
if(!['linux','darwin'].includes(process.platform))throw new Error('Unsupported native attestation platform.');
const root=fileURLToPath(new URL('..',import.meta.url)),source=join(root,'native'),build=join(root,'.native-build',process.platform+'-'+process.arch),output=join(source,'bin',process.platform+'-'+process.arch);
const architecture=process.platform==='darwin'?['-DCMAKE_OSX_ARCHITECTURES='+(process.arch==='arm64'?'arm64':'x86_64')]:[];
const runtime=join(build,'bin');
for(const args of [['-S',source,'-B',build,'-DCMAKE_BUILD_TYPE=Release','-DCMAKE_RUNTIME_OUTPUT_DIRECTORY='+runtime,'-DCMAKE_RUNTIME_OUTPUT_DIRECTORY_RELEASE='+runtime,...architecture],['--build',build,'--config','Release','--parallel','2']]){
  const result=spawnSync('cmake',args,{stdio:'inherit',shell:false});if(result.status!==0)process.exit(result.status??1);
}
mkdirSync(output,{recursive:true,mode:0o755});const binary=join(output,'nullus-editor-peer'),temporary=join(output,'.peer-'+randomUUID());
try{copyFileSync(join(runtime,'nullus-editor-peer'),temporary,constants.COPYFILE_EXCL);chmodSync(temporary,0o755);renameSync(temporary,binary);}
finally{try{unlinkSync(temporary);}catch{/* successful rename or absent staging file */}}
process.stdout.write('Native peer helper installed for '+process.platform+'-'+process.arch+'\n');
