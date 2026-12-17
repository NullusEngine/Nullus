import { startAdapter } from './adapter.js';
import { options, portOf, required } from './cli.js';
import { publicError } from './errors.js';
import { Logger } from './logger.js';
import { assertNodeVersion } from './version.js';
import { readHostTrust } from './authority-state.js';
import { readPrivateJson } from './private-files.js';
import { checkCredential } from './signatures.js';

const logger=new Logger();
try{
  assertNodeVersion();
  if(process.argv[2]==='--help')process.stderr.write('node dist/src/adapter-main.js --port N --trust <pinned-host-public.json> --credential <client-key.json>\nOptional legacy mode: --mode bootstrap and NULLUS_AI_READ_TOKEN; health only.\n');
  else{
    const args=options(process.argv.slice(2),['--port','--trust','--credential','--mode']);
    const token=process.env.NULLUS_AI_READ_TOKEN;delete process.env.NULLUS_AI_READ_TOKEN;
    const mode=args.get('--mode')??'client';if(!['client','bootstrap'].includes(mode))throw new Error('Unsupported Adapter mode');
    const trust=readHostTrust(required(args,'--trust'));
    const clientOptions=mode==='bootstrap'?{trust,role:'bootstrap' as const,...(token?{bootstrapToken:token}:{})}:{trust,credential:checkCredential(readPrivateJson(required(args,'--credential')))};
    const adapter=await startAdapter({port:portOf(required(args,'--port')),clientOptions,logger});
    process.once('SIGINT',()=>{void adapter.close();});process.once('SIGTERM',()=>{void adapter.close();});
  }
}catch(error){logger.write('adapter_start_failed',{code:publicError(error).code});process.exitCode=1;}
