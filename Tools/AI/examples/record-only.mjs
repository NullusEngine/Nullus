// Offline local metadata example. Not an RPC endpoint or an execution backend.
import { randomUUID } from 'node:crypto';
import { OperationStore } from '../dist/src/operation-store.js';
import { BOOTSTRAP_READER, assertNodeVersion } from '../dist/src/version.js';

assertNodeVersion();
if (process.argv.length !== 3) throw new Error('Usage: node examples/record-only.mjs <dedicated-state-directory>; stop Host first.');
const store = new OperationStore(process.argv[2]);
try {
  const { operation } = store.submitRecord(BOOTSTRAP_READER, {
    schemaVersion: 1,
    taskId: randomUUID(), sessionId: randomUUID(), idempotencyKey: randomUUID(),
    kind: 'recordOnly', parameters: { example: 'P1-01 metadata only; nothing will execute' },
    deadline: new Date(Date.now() + 3600000).toISOString()
  });
  process.stdout.write(`${JSON.stringify({ operationId: operation.operationId, state: operation.state })}\n`);
} finally { store.close(); }
