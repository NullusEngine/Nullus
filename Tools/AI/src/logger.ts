import type { Writable } from 'node:stream';
import type { ErrorCode } from './contracts.generated.js';

// Whitelisted metadata only. No generic arbitrary-object or raw-error logging.
export interface LogFields { code?: ErrorCode; requestId?: string; correlationId?: string; operationId?: string; port?: number; version?: string; }
export class Logger {
  constructor(private readonly sink: Writable = process.stderr) {}
  write(event: string, fields: LogFields = {}): void {
    this.sink.write(`${JSON.stringify({ at: new Date().toISOString(), event, ...fields })}\n`);
  }
}
