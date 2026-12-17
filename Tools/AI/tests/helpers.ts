import { mkdtempSync, rmSync, realpathSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join, resolve } from 'node:path';
import { fileURLToPath } from 'node:url';
import { randomBytes, randomUUID } from 'node:crypto';
import { spawn, type ChildProcessWithoutNullStreams } from 'node:child_process';
import { once } from 'node:events';
import assert from 'node:assert/strict';
import { ControlFailure } from '../src/errors.js';
import type { RecordSubmission } from '../src/contracts.generated.js';
import { Logger } from '../src/logger.js';
import { Writable } from 'node:stream';

export const packageRoot = fileURLToPath(new URL('../..', import.meta.url));
export function temporary(): { root: string; cleanup(): void } {
  const root = mkdtempSync(join(realpathSync(tmpdir()), 'nullus-ai-test-'));
  return { root, cleanup: () => rmSync(root, { recursive: true, force: true, maxRetries: 5, retryDelay: 100 }) };
}
export const token = () => randomBytes(32).toString('hex');
export const future = () => new Date(Date.now() + 60000).toISOString();
export function record(overrides: Partial<RecordSubmission> = {}): RecordSubmission {
  return { schemaVersion: 1, taskId: randomUUID(), sessionId: randomUUID(), idempotencyKey: randomUUID(), kind: 'recordOnly', parameters: { note: 'metadata only; no executor' }, deadline: future(), ...overrides };
}
export function failure(code: string): (error: unknown) => boolean {
  return (error: unknown) => error instanceof ControlFailure && error.code === code;
}
export function logCapture(): { logger: Logger; messages: string[] } {
  const messages: string[] = [];
  return { logger: new Logger(new Writable({ write(chunk, _encoding, callback) { messages.push(String(chunk)); callback(); } })), messages };
}
export function child(script: string, args: string[], readToken: string): ChildProcessWithoutNullStreams {
  // No cloud credentials, Codex config or unrelated application env reaches fixtures.
  const environment: NodeJS.ProcessEnv = { NULLUS_AI_READ_TOKEN: readToken };
  for (const key of ['SystemRoot', 'WINDIR', 'TEMP', 'TMP']) if (process.env[key]) environment[key] = process.env[key];
  return spawn(process.execPath, [resolve(packageRoot, script), ...args], { cwd: packageRoot, env: environment, stdio: 'pipe', windowsHide: true });
}
export async function exitOf(process: ChildProcessWithoutNullStreams): Promise<{ code: number | null; signal: string | null }> {
  if (process.exitCode !== null || process.signalCode !== null) return { code: process.exitCode, signal: process.signalCode };
  const timer = setTimeout(() => process.kill('SIGKILL'), 10000);
  try { const [code, signal] = await once(process, 'exit'); return { code, signal }; }
  finally { clearTimeout(timer); }
}
export async function launchHost(directory: string, readToken: string): Promise<{ process: ChildProcessWithoutNullStreams; port: number; stdout: () => string; stderr: () => string }> {
  const process = child('dist/src/host-main.js', ['--state-dir', directory, ...(readToken?['--bootstrap-until',new Date(Date.now()+60000).toISOString()]:[])], readToken);
  let out = '', err = '';
  process.stdout.on('data', b => { out += String(b); });
  process.stderr.on('data', b => { err += String(b); });
  const port = await new Promise<number>((resolve, reject) => {
    const timer = setTimeout(() => { process.kill('SIGKILL'); reject(new Error(`Host startup timed out: ${err}`)); }, 20000);
    const inspect = () => {
      for (const line of err.split('\n')) {
        try { const entry = JSON.parse(line) as { event?: string; port?: number }; if (entry.event === 'host_ready' && entry.port) { clearTimeout(timer); process.stderr.off('data', inspect); resolve(entry.port); } } catch { /* native SQLite warning is stderr only */ }
      }
    };
    process.stderr.on('data', inspect);
    process.once('exit', () => { clearTimeout(timer); reject(new Error(`Host exited during startup: ${err}`)); });
  });
  assert.ok(port > 0);
  return { process, port, stdout: () => out, stderr: () => err };
}
