import { randomUUID } from 'node:crypto';
import { DatabaseSync } from 'node:sqlite';
import type { Cancellation, Id, JsonValue, Operation, OperationReceipt, OperationState, RecordSubmission } from './contracts.generated.js';
import { ControlFailure } from './errors.js';
import { canonicalJson, hashJson } from './json.js';
import { assertDeadline, validate } from './validation.js';
import { ControlDatabase } from './database.js';

const terminal = new Set<OperationState>(['Succeeded', 'Failed', 'Cancelled', 'Interrupted', 'NeedsReconciliation']);
const allowed: Record<OperationState, OperationState[]> = {
  Queued: ['Running', 'Cancelled'], Running: ['Succeeded', 'Failed', 'CancelRequested', 'Interrupted', 'NeedsReconciliation'],
  CancelRequested: ['Succeeded', 'Failed', 'Cancelled', 'Interrupted', 'NeedsReconciliation'],
  Succeeded: [], Failed: [], Cancelled: [], Interrupted: [], NeedsReconciliation: []
};
type Row = { document: string };

/** Trusted in-process ledger API only. It records state; it never runs work.
 * There is deliberately no submit/cancel/transition method on IPC or MCP.
 */
export class OperationStore {
  private readonly db: DatabaseSync;
  private readonly database: ControlDatabase;
  private readonly ownsDatabase: boolean;
  private closed = false;
  constructor(directory: string | ControlDatabase) {
    this.ownsDatabase = typeof directory === 'string';
    this.database = typeof directory === 'string' ? new ControlDatabase(directory) : directory;
    this.db = this.database.sql;
    try {
      // Recover in bounded batches instead of loading the complete ledger.
      for (;;) {
        const rows = this.db.prepare("SELECT document FROM operations WHERE json_extract(document, '$.state') IN ('Running', 'CancelRequested') LIMIT 128").all() as Row[];
        if (!rows.length) break;
        for (const row of rows) {
          const operation = this.decode(row.document);
          this.transition(operation.ownerPrincipalId, operation.operationId, operation.revision, 'NeedsReconciliation');
        }
      }
    } catch (error) {
      if (this.ownsDatabase) this.database.close();
      if (error instanceof ControlFailure) throw error;
      const code = (error as { errcode?: number }).errcode;
      if (code === 5 || code === 6) throw new ControlFailure('HostBusy', 'Operation Store is already owned by another process.', true);
      throw new ControlFailure('StorageIncompatible', 'Operation Store could not be opened safely.');
    }
  }
  private decode(document: string): Operation { return validate('Operation', JSON.parse(document)); }
  private transaction<T>(body: () => T): T {
    this.db.exec('BEGIN IMMEDIATE');
    try { const result = body(); this.db.exec('COMMIT'); return result; }
    catch (error) { this.db.exec('ROLLBACK'); throw error; }
  }
  private receipt(operation: Operation, requestHash: string): OperationReceipt {
    return validate('OperationReceipt', { schemaVersion: 1, operationId: operation.operationId, requestHash, state: operation.state, revision: operation.revision, recordedAt: operation.updatedAt });
  }
  private appendReceipt(operation: Operation, requestHash: string): void {
    this.db.prepare('INSERT INTO receipts VALUES (?, ?, ?)').run(operation.operationId, operation.revision, JSON.stringify(this.receipt(operation, requestHash)));
  }
  submitRecord(owner: Id, input: unknown): { operation: Operation; receipt: OperationReceipt; reused: boolean } {
    validate('Id', owner);
    const request: RecordSubmission = validate('RecordSubmission', input);
    const requestHash = hashJson(request);
    return this.transaction(() => {
      const existing = this.db.prepare('SELECT document, request_hash FROM operations WHERE principal_id=? AND task_id=? AND idempotency_key=?').get(owner, request.taskId, request.idempotencyKey) as (Row & { request_hash: string }) | undefined;
      if (existing) {
        if (existing.request_hash !== requestHash) throw new ControlFailure('IdempotencyConflict', 'Idempotency key is already bound to different parameters.');
        const operation = this.decode(existing.document);
        return { operation, receipt: this.receipt(operation, requestHash), reused: true };
      }
      assertDeadline(request.deadline);
      const now = new Date().toISOString();
      const operation: Operation = validate('Operation', { operationId: randomUUID(), ownerPrincipalId: owner, ...request,
        parametersHash: hashJson(request.parameters), state: 'Queued', revision: 1, createdAt: now, updatedAt: now, result: null, error: null });
      this.db.prepare('INSERT INTO operations VALUES (?, ?, ?, ?, ?, ?)').run(operation.operationId, owner, request.taskId, request.idempotencyKey, requestHash, JSON.stringify(operation));
      this.appendReceipt(operation, requestHash);
      return { operation, receipt: this.receipt(operation, requestHash), reused: false };
    });
  }
  get(owner: Id, id: Id): Operation {
    validate('Id', owner); validate('Id', id);
    const row = this.db.prepare('SELECT document FROM operations WHERE id=? AND principal_id=?').get(id, owner) as Row | undefined;
    if (!row) throw new ControlFailure('OperationNotFound', 'Operation is unavailable for this principal.');
    return this.decode(row.document);
  }
  getReceipts(owner: Id, id: Id): OperationReceipt[] {
    this.get(owner, id);
    return (this.db.prepare('SELECT document FROM receipts WHERE operation_id=? ORDER BY revision').all(id) as Row[]).map(row => validate('OperationReceipt', JSON.parse(row.document)));
  }
  transition(owner: Id, id: Id, expectedRevision: number, next: OperationState, result: JsonValue = null, error: Operation['error'] = null): Operation {
    validate('OperationState', next); canonicalJson(result);
    return this.transaction(() => {
      const previous = this.get(owner, id);
      if (previous.revision !== expectedRevision) throw new ControlFailure('StateConflict', 'Operation revision changed.');
      if (!allowed[previous.state].includes(next)) throw new ControlFailure('StateConflict', 'Operation state transition is not allowed.');
      if (next === 'Running') assertDeadline(previous.deadline);
      if (next === 'Failed' && !error) throw new ControlFailure('InvalidSchema', 'Failed records require a structured error.');
      const operation = validate('Operation', { ...previous, state: next, revision: previous.revision + 1, updatedAt: new Date().toISOString(), result, error });
      const row = this.db.prepare('SELECT request_hash FROM operations WHERE id=?').get(id) as { request_hash: string };
      this.db.prepare('UPDATE operations SET document=? WHERE id=?').run(JSON.stringify(operation), id);
      this.appendReceipt(operation, row.request_hash);
      return operation;
    });
  }
  requestCancellation(owner: Id, input: unknown): Operation {
    const request: Cancellation = validate('Cancellation', input);
    const operation = this.get(owner, request.operationId);
    if (operation.revision !== request.expectedRevision) throw new ControlFailure('StateConflict', 'Operation revision changed.');
    if (terminal.has(operation.state) || operation.state === 'CancelRequested') return operation;
    return this.transition(owner, operation.operationId, operation.revision, operation.state === 'Queued' ? 'Cancelled' : 'CancelRequested');
  }
  close(): void { if (!this.closed) { if (this.ownsDatabase) this.database.close(); this.closed = true; } }
}
