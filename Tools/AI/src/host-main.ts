import { ControlHost } from './control-host.js';
import { options, portOf, required } from './cli.js';
import { publicError } from './errors.js';
import { Logger } from './logger.js';
import { assertNodeVersion } from './version.js';

const logger=new Logger();let host:ControlHost|undefined;
try{
  assertNodeVersion();
  if(process.argv[2]==='--help')process.stderr.write('node dist/src/host-main.js --state-dir <protected-state> [--port N] [--bootstrap-until UTC]\nInitialize with console init first. Legacy token is optional, timed, health-only.\n');
  else{
    const args=options(process.argv.slice(2),['--state-dir','--port','--bootstrap-until']);
    const token=process.env.NULLUS_AI_READ_TOKEN??'';delete process.env.NULLUS_AI_READ_TOKEN;
    const until=args.get('--bootstrap-until');
    host=new ControlHost({stateDirectory:required(args,'--state-dir'),port:portOf(args.get('--port')??'0',true),logger,...(until?{bootstrap:{token,expiresAt:until}}:{})});
    await host.start();
    const shutdown=()=>{void host?.close().catch(()=>{logger.write('shutdown_failed',{code:'InternalError'});process.exitCode=1;});};
    process.once('SIGINT',shutdown);process.once('SIGTERM',shutdown);
  }
}catch(error){logger.write('host_start_failed',{code:publicError(error).code});await host?.close();process.exitCode=1;}
