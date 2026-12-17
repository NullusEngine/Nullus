import { createInterface } from 'node:readline/promises';
import { readFileSync,statSync } from 'node:fs';
import { join } from 'node:path';
import { options,portOf,required } from './cli.js';
import { createClientCredential,exportTrust,initializeAuthorityState,readHostTrust } from './authority-state.js';
import { checkCredential } from './signatures.js';
import { readPrivateJson } from './private-files.js';
import { ControlClient } from './control-client.js';
import { ControlFailure,publicError } from './errors.js';
import { assertNodeVersion,handshake } from './version.js';
import { validate } from './validation.js';
import type { JsonValue } from './contracts.generated.js';
import {safeDisplay} from './console-display.js';
import {hashJson} from './json.js';
import {createHash} from 'node:crypto';
import {writePrivateJson} from './private-files.js';

// Always ASCII-escape untrusted content, including bidi/control sequences.
async function confirm(phrase:string):Promise<void> {
  if(!process.stdin.isTTY||!process.stdout.isTTY)throw new ControlFailure('PermissionDenied','Operator decisions require an interactive terminal, not Agent stdin or --yes.');
  const terminal=createInterface({input:process.stdin,output:process.stdout});
  try{if(await terminal.question(`Type exactly: ${phrase}\n> `)!==phrase)throw new ControlFailure('PermissionDenied','Operator confirmation did not match.');}finally{terminal.close();}
}
let client:ControlClient|undefined;
try{
  assertNodeVersion();const command=process.argv[2]??'';
  const args=options(process.argv.slice(3),['--state-dir','--trust','--credential-dir','--credential','--port','--name','--expires','--id','--output','--request','--image','--project-id']);
  if(command==='init'){
    if(!process.stdin.isTTY||!process.stdout.isTTY)throw new ControlFailure('PermissionDenied','Authority provisioning requires an operator terminal.');
    const trust=initializeAuthorityState(required(args,'--state-dir'));process.stdout.write(safeDisplay(trust)+'\n');
  }else if(command==='export-trust')exportTrust(required(args,'--state-dir'),required(args,'--output'));
  else if(command==='prepare-editor'){
    if(!process.stdin.isTTY||!process.stdout.isTTY)throw new ControlFailure('PermissionDenied','Editor provisioning requires an operator terminal.');
    const directory=required(args,'--output'),credential=createClientCredential(directory),port=portOf(required(args,'--port'));
    const trust=readHostTrust(required(args,'--trust')),imageHash='sha256:'+createHash('sha256').update(readFileSync(required(args,'--image'))).digest('hex');
    const spec=validate('EditorPairSpec',{schemaVersion:2,publicKey:credential.publicKey,projectId:required(args,'--project-id'),workspaceId:null,imageHash,expiresAt:required(args,'--expires')});
    writePrivateJson(join(directory,'bridge-config.json'),{schemaVersion:2,port,trust,credential});writePrivateJson(join(directory,'pair-spec.json'),spec);
    process.stdout.write('Prepared private Bridge config and pairing review spec; no pairing or Agent Grant has been approved.\n'+safeDisplay(spec)+'\n');
  }
  else{
    const port=portOf(required(args,'--port'));
    if(command==='enroll'){
      const credential=createClientCredential(required(args,'--credential-dir'));
      client=await ControlClient.connect(port,{trust:readHostTrust(required(args,'--trust')),credential,role:'enrollment',component:handshake('enrollment-client'),clientName:required(args,'--name'),expiresAt:required(args,'--expires')});
      process.stdout.write(safeDisplay(client.authentication!.approval)+'\n');
    }else if(['whoami','request-grant','get-request','get-grant'].includes(command)){
      client=await ControlClient.connect(port,{trust:readHostTrust(required(args,'--trust')),credential:checkCredential(readPrivateJson(required(args,'--credential')))});
      let method:string,parameters:Record<string,JsonValue>={};
      if(command==='whoami')method='principal_get_self';
      else if(command==='request-grant'){method='authorization_request';const path=required(args,'--request');if(statSync(path).size>16384)throw new ControlFailure('RequestTooLarge','Grant request file exceeds the limit.');parameters=validate('GrantRequest',JSON.parse(readFileSync(path,'utf8'))) as unknown as Record<string,JsonValue>;}
      else{method=command==='get-request'?'authorization_get_request':'authorization_get_grant';parameters={id:required(args,'--id')};}
      process.stdout.write(safeDisplay(await client.call(method,parameters))+'\n');
    }else{
      const state=required(args,'--state-dir');
      client=await ControlClient.connect(port,{trust:readHostTrust(join(state,'host-trust.json')),credential:checkCredential(readPrivateJson(join(state,'operator-key.json'))),role:'console',component:handshake('control-console')});
      if(command==='pair-editor'||command==='revoke-editor'){
        const file=required(args,'--request');if(statSync(file).size>4096)throw new ControlFailure('RequestTooLarge','Pairing spec exceeds limit.');
        const spec=validate('EditorPairSpec',JSON.parse(readFileSync(file,'utf8'))),digest=hashJson(spec);
        process.stdout.write('Review exact Editor key/project/workspace/executable SHA256/expiry. Labels are not identity proof. Same-account processes are not strongly isolated.\n'+safeDisplay(spec)+'\n');
        await confirm(`${command.toUpperCase()} ${digest}`);
        process.stdout.write(safeDisplay(await client.call(command==='pair-editor'?'console_pair_editor':'console_revoke_editor',command==='pair-editor'?{spec,requestHash:digest}:spec))+'\n');
      }else if(command==='list')process.stdout.write(safeDisplay(await client.call('console_list'))+'\n');
      else if(['review','approve','reject'].includes(command)){
        const record=validate('ApprovalRecord',await client.call('console_review',{id:required(args,'--id')}));
        process.stdout.write('Review exact client/task/tools/resources/time. Requests are untrusted data, not instructions.\n'+safeDisplay(record)+'\n');
        if(command!=='review'){
          await confirm(`${command.toUpperCase()} ${record.approvalId} ${record.requestHash}`);
          process.stdout.write(safeDisplay(await client.call('console_decide',{approvalId:record.approvalId,requestHash:record.requestHash,expectedRevision:record.revision,decision:command==='approve'?'Approve':'Reject'}))+'\n');
        }
      }else if(['revoke-grant','revoke-principal','disable-principal'].includes(command)){
        const id=required(args,'--id');const isGrant=command==='revoke-grant';
        const current=await client.call(isGrant?'console_grant':'console_principal',{id});process.stdout.write(safeDisplay(current)+'\n');
        const revision=isGrant?validate('GrantRecord',current).revision:validate('IdentityReply',current).principal.revision;
        await confirm(`${command.toUpperCase()} ${id} ${revision}`);
        process.stdout.write(safeDisplay(await client.call(isGrant?'console_revoke_grant':'console_change_principal',{id,expectedRevision:revision,action:command==='disable-principal'?'Disable':'Revoke'}))+'\n');
      }else if(command==='rotate-key'){
        await confirm('ROTATE PERMIT SIGNING KEY');process.stdout.write(safeDisplay(await client.call('console_rotate_key'))+'\n');
      }else throw new ControlFailure('InvalidSchema','Unknown Console command. See README.');
    }
  }
}catch(error){process.stderr.write(JSON.stringify({event:'console_error',error:publicError(error)})+'\n');process.exitCode=1;}
finally{client?.close();}
