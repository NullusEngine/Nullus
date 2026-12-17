import { test } from 'node:test';
import assert from 'node:assert/strict';
import { randomUUID } from 'node:crypto';
import { DatabaseSync } from 'node:sqlite';
import { mkdirSync, symlinkSync } from 'node:fs';
import { join } from 'node:path';
import { OperationStore } from '../src/operation-store.js';
import { BOOTSTRAP_READER } from '../src/version.js';
import { validate } from '../src/validation.js';
import { failure, record, temporary } from './helpers.js';

test('submit, query, persisted receipts, idempotency and owner scope', () => {
  const dir = temporary();
  let store = new OperationStore(dir.root);
  try {
    const request = record({ parameters: { b: 2, a: 1 } });
    const first = store.submitRecord(BOOTSTRAP_READER, request);
    validate('Operation', first.operation); validate('OperationReceipt', first.receipt);
    const again = store.submitRecord(BOOTSTRAP_READER, { ...request, parameters: { a: 1, b: 2 } });
    assert.equal(again.reused, true); assert.equal(again.operation.operationId, first.operation.operationId);
    assert.throws(() => store.submitRecord(BOOTSTRAP_READER, { ...request, parameters: { a: 9 } }), failure('IdempotencyConflict'));
    assert.throws(() => store.get(randomUUID(), first.operation.operationId), failure('OperationNotFound'));
    assert.equal(store.getReceipts(BOOTSTRAP_READER, first.operation.operationId).length, 1);
    store.close(); store = new OperationStore(dir.root);
    assert.deepEqual(store.get(BOOTSTRAP_READER, first.operation.operationId), first.operation);
    assert.equal(store.submitRecord(BOOTSTRAP_READER, request).reused, true);
    assert.equal(store.submitRecord(randomUUID(), request).reused, false);
    assert.equal(store.submitRecord(BOOTSTRAP_READER, { ...request, taskId: randomUUID() }).reused, false);
  } finally { store.close(); dir.cleanup(); }
});
test('cancellation is immediate for queued records and only a request for running work', () => {
  const dir = temporary(); const store = new OperationStore(dir.root);
  try {
    const queued = store.submitRecord(BOOTSTRAP_READER, record()).operation;
    const cancelled = store.requestCancellation(BOOTSTRAP_READER, { operationId: queued.operationId, expectedRevision: 1 });
    assert.equal(cancelled.state, 'Cancelled');
    assert.throws(() => store.transition(BOOTSTRAP_READER, queued.operationId, cancelled.revision, 'Running'), failure('StateConflict'));
    const created = store.submitRecord(BOOTSTRAP_READER, record()).operation;
    const running = store.transition(BOOTSTRAP_READER, created.operationId, 1, 'Running');
    const requested = store.requestCancellation(BOOTSTRAP_READER, { operationId: running.operationId, expectedRevision: running.revision });
    assert.equal(requested.state, 'CancelRequested');
    const completed = store.transition(BOOTSTRAP_READER, running.operationId, requested.revision, 'Succeeded', { completedBeforeCancellation: true });
    assert.equal(completed.state, 'Succeeded');
    assert.throws(() => store.requestCancellation(BOOTSTRAP_READER, { operationId: running.operationId, expectedRevision: 1 }), failure('StateConflict'));
    assert.equal(store.getReceipts(BOOTSTRAP_READER, running.operationId).length, 4);
  } finally { store.close(); dir.cleanup(); }
});
test('expired submissions and executable operation kinds cannot enter the record store', () => {
  const dir = temporary(); const store = new OperationStore(dir.root);
  try {
    assert.throws(() => store.submitRecord(BOOTSTRAP_READER, record({ deadline: new Date(Date.now() - 1).toISOString() })), failure('DeadlineExceeded'));
    for (const kind of ['build', 'shell', 'editor_scene_create', 'paidGeneration'])
      assert.throws(() => store.submitRecord(BOOTSTRAP_READER, { ...record(), kind }), failure('InvalidSchema'));
    assert.throws(() => store.submitRecord(BOOTSTRAP_READER, { ...record(), principalId: randomUUID(), approved: true }), failure('InvalidSchema'));
    assert.throws(() => store.submitRecord(BOOTSTRAP_READER, record({ parameters: 'x'.repeat(32769) })), failure('InvalidSchema'));
  } finally { store.close(); dir.cleanup(); }
});
test('restart marks unconfirmed running and cancellation records for reconciliation without replay', () => {
  const dir = temporary(); let store = new OperationStore(dir.root);
  try {
    const op = store.submitRecord(BOOTSTRAP_READER, record()).operation;
    store.transition(BOOTSTRAP_READER, op.operationId, 1, 'Running');
    store.close(); store = new OperationStore(dir.root);
    const recovered = store.get(BOOTSTRAP_READER, op.operationId);
    assert.equal(recovered.state, 'NeedsReconciliation'); assert.equal(recovered.revision, 3);
    store.close(); store = new OperationStore(dir.root);
    assert.equal(store.get(BOOTSTRAP_READER, op.operationId).revision, 3);
  } finally { store.close(); dir.cleanup(); }
});
test('newer storage schema is refused without resetting or migrating it', () => {
  const dir = temporary();
  try {
    const db = new DatabaseSync(join(dir.root, 'operations.sqlite')); db.exec('PRAGMA user_version=42'); db.close();
    assert.throws(() => new OperationStore(dir.root), failure('StorageIncompatible'));
    const after = new DatabaseSync(join(dir.root, 'operations.sqlite')); assert.equal(after.prepare('PRAGMA user_version').get()?.user_version, 42); after.close();
  } finally { dir.cleanup(); }
});
test('dedicated state paths refuse asset roots and symlink/junction escapes', () => {
  const dir = temporary();
  try {
    assert.throws(() => new OperationStore(join(dir.root, 'Assets', 'AI')), failure('PermissionDenied'));
    const actual = join(dir.root, 'actual'); mkdirSync(actual);
    symlinkSync(actual, join(dir.root, 'alias'), process.platform === 'win32' ? 'junction' : 'dir');
    assert.throws(() => new OperationStore(join(dir.root, 'alias')), failure('PermissionDenied'));
  } finally { dir.cleanup(); }
});
