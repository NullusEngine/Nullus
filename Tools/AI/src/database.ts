import { DatabaseSync } from 'node:sqlite';
import { join } from 'node:path';
import { chmodSync } from 'node:fs';
import { prepareStateDirectory } from './state-directory.js';
import { ControlFailure } from './errors.js';

/** One exclusive connection shared by auth and operation transactions. */
export class ControlDatabase {
  readonly sql: DatabaseSync;
  private closed = false;
  private inside = false;
  get transactionActive(): boolean { return this.inside; }
  constructor(directory: string) {
    const root = prepareStateDirectory(directory);
    this.sql = new DatabaseSync(join(root, 'operations.sqlite'), { allowExtension: false });
    try {
      // SQLite derives WAL/journal permissions from the database file. Protect
      // it before any PRAGMA/DDL can create recovery files under umask 022.
      if (process.platform !== 'win32') chmodSync(join(root, 'operations.sqlite'), 0o600);
      this.sql.exec('PRAGMA busy_timeout=0; PRAGMA trusted_schema=OFF; PRAGMA foreign_keys=ON; PRAGMA locking_mode=EXCLUSIVE;');
      const version = this.sql.prepare('PRAGMA user_version').get() as { user_version: number };
      if (![0, 1, 2, 3].includes(version.user_version)) throw new ControlFailure('StorageIncompatible', 'Unsupported Control database version.');
      this.sql.exec('PRAGMA journal_mode=WAL; PRAGMA synchronous=FULL;');
      this.transaction(() => {
        if (version.user_version === 0) {
          if (this.sql.prepare("SELECT name FROM sqlite_master WHERE type='table'").all().length)
            throw new ControlFailure('StorageIncompatible', 'Unversioned nonempty database is not a Control Store.');
          this.sql.exec(`CREATE TABLE operations (id TEXT PRIMARY KEY, principal_id TEXT NOT NULL, task_id TEXT NOT NULL, idempotency_key TEXT NOT NULL, request_hash TEXT NOT NULL, document TEXT NOT NULL, UNIQUE(principal_id, task_id, idempotency_key));
            CREATE TABLE receipts (operation_id TEXT NOT NULL REFERENCES operations(id), revision INTEGER NOT NULL, document TEXT NOT NULL, PRIMARY KEY(operation_id, revision));`);
        }
        if (version.user_version < 2) {
          this.sql.exec(`CREATE TABLE authority_meta (key TEXT PRIMARY KEY, value TEXT NOT NULL);
            INSERT INTO authority_meta VALUES ('sequence','1'),('policyRevision','1');
            CREATE TABLE principals (id TEXT PRIMARY KEY, public_key TEXT NOT NULL UNIQUE, document TEXT NOT NULL);
            CREATE TABLE approvals (id TEXT PRIMARY KEY, owner_key TEXT NOT NULL, request_hash TEXT NOT NULL, document TEXT NOT NULL, UNIQUE(owner_key,request_hash));
            CREATE TABLE grants (id TEXT PRIMARY KEY, principal_id TEXT NOT NULL REFERENCES principals(id), task_id TEXT NOT NULL, document TEXT NOT NULL);
            CREATE INDEX grants_owner ON grants(principal_id,task_id);
            CREATE TABLE signing_keys (id TEXT PRIMARY KEY, public_key TEXT NOT NULL, private_key TEXT NOT NULL, active INTEGER NOT NULL CHECK(active IN (0,1)));
            CREATE UNIQUE INDEX one_active_key ON signing_keys(active) WHERE active=1;
            CREATE TABLE invocations (principal_id TEXT NOT NULL, task_id TEXT NOT NULL, idempotency_key TEXT NOT NULL, request_hash TEXT NOT NULL, operation_id TEXT NOT NULL, outcome TEXT, PRIMARY KEY(principal_id,task_id,idempotency_key));
            CREATE UNIQUE INDEX invocation_operation ON invocations(principal_id,operation_id);
            CREATE TABLE permits (id TEXT PRIMARY KEY, principal_id TEXT NOT NULL, task_id TEXT NOT NULL, idempotency_key TEXT NOT NULL, document TEXT NOT NULL, consumed INTEGER NOT NULL DEFAULT 0 CHECK(consumed IN (0,1)));
            CREATE TABLE auth_audit (sequence INTEGER PRIMARY KEY AUTOINCREMENT, event TEXT NOT NULL, subject_id TEXT NOT NULL, at TEXT NOT NULL);
            PRAGMA user_version=2;`);
        }
        if(version.user_version<3) this.sql.exec(`CREATE TABLE editor_pairings(public_key TEXT PRIMARY KEY,document TEXT NOT NULL,revoked INTEGER NOT NULL CHECK(revoked IN (0,1))); PRAGMA user_version=3;`);
        // Validate expected tables even on an allegedly versioned database.
        for (const table of ['operations','receipts','principals','approvals','grants','signing_keys','invocations','permits','auth_audit','authority_meta','editor_pairings']) this.sql.prepare(`SELECT 1 FROM ${table} LIMIT 0`).all();
      });
    } catch (error) {
      this.sql.close();
      if (error instanceof ControlFailure) throw error;
      const code = (error as { errcode?: number }).errcode;
      if (code === 5 || code === 6) throw new ControlFailure('HostBusy', 'Control Store is owned by another process.', true);
      throw new ControlFailure('StorageIncompatible', 'Control Store could not be opened safely.');
    }
  }
  transaction<T>(body: () => T): T {
    if(this.inside)throw new ControlFailure('StateConflict','Nested Control transaction is not permitted.');
    this.sql.exec('BEGIN IMMEDIATE');
    this.inside=true;
    try { const value = body(); this.sql.exec('COMMIT'); return value; }
    catch (error) { this.sql.exec('ROLLBACK'); throw error; }
    finally { this.inside=false; }
  }
  close(): void { if (!this.closed) { this.sql.close(); this.closed = true; } }
}
