import type { Socket } from 'node:net';
import { ControlFailure } from './errors.js';
import { MAX_MESSAGE_BYTES, parseMessage } from './validation.js';

export function readLines(socket: Socket, onMessage: (message: unknown) => void, onError: (error: unknown) => void): void {
  let pending = Buffer.alloc(0);
  socket.on('data', (chunk: Buffer) => {
    try {
      let offset = 0;
      while (offset < chunk.length) {
        const newline = chunk.indexOf(10, offset);
        const end = newline < 0 ? chunk.length : newline;
        const fragment = chunk.subarray(offset, end);
        if (pending.length + fragment.length > MAX_MESSAGE_BYTES) throw new ControlFailure('RequestTooLarge', 'Request exceeds 65536 bytes.');
        pending = pending.length ? Buffer.concat([pending, fragment]) : Buffer.from(fragment);
        if (newline < 0) break;
        const message = parseMessage(pending); pending = Buffer.alloc(0);
        onMessage(message);
        offset = newline + 1;
        if (socket.destroyed) return;
      }
    } catch (error) { pending = Buffer.alloc(0); onError(error); }
  });
}
export function sendLine(socket: Socket, value: unknown): void {
  const text = JSON.stringify(value);
  if (Buffer.byteLength(text) > MAX_MESSAGE_BYTES || socket.writableLength > 2 * MAX_MESSAGE_BYTES)
    throw new ControlFailure('RequestTooLarge', 'Response exceeds the IPC budget.');
  socket.write(`${text}\n`);
}
