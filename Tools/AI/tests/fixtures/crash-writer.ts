import { OperationStore } from '../../src/operation-store.js';
import { BOOTSTRAP_READER } from '../../src/version.js';
import { record } from '../helpers.js';
const directory = process.argv[2];
if (!directory) throw new Error('Missing state directory');
if(process.platform!=='win32')process.umask(0o022);
const store = new OperationStore(directory);
const queued = store.submitRecord(BOOTSTRAP_READER, record()).operation;
const running = store.submitRecord(BOOTSTRAP_READER, record()).operation;
store.transition(BOOTSTRAP_READER, running.operationId, 1, 'Running');
process.stdout.write(`${JSON.stringify({ queued: queued.operationId, running: running.operationId })}\n`);
// Deliberately keep the SQLite connection open until the parent kills us.
setInterval(() => {}, 1000);
