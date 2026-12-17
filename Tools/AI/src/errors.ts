import { randomUUID } from 'node:crypto';
import type { ControlError, ErrorCode } from './contracts.generated.js';

export class ControlFailure extends Error {
  constructor(readonly code: ErrorCode, message: string, readonly retryable = false) { super(message); }
}
export function publicError(error: unknown, correlationId = randomUUID()): ControlError {
  if (error instanceof ControlFailure)
    return { code: error.code, message: error.message, retryable: error.retryable, correlationId };
  // Never echo SQL, request parameters, token values, environment or local paths.
  return { code: 'InternalError', message: 'Internal Control service failure.', retryable: false, correlationId };
}
