import { createHash } from 'node:crypto';
import { ControlFailure } from './errors.js';
import { checkShape, MAX_MESSAGE_BYTES } from './validation.js';
import type { Hash } from './contracts.generated.js';

export function canonicalJson(value: unknown): string {
  checkShape(value);
  const encode = (item: unknown): string => {
    if (Array.isArray(item)) return `[${item.map(encode).join(',')}]`;
    if (item && typeof item === 'object') return `{${Object.keys(item).sort().map(key => `${JSON.stringify(key)}:${encode((item as Record<string, unknown>)[key])}`).join(',')}}`;
    return JSON.stringify(item);
  };
  const text = encode(value);
  if (Buffer.byteLength(text) > MAX_MESSAGE_BYTES / 2) throw new ControlFailure('RequestTooLarge', 'Operation data exceeds 32768 bytes.');
  return text;
}
export function hashJson(value: unknown): Hash {
  return `sha256:${createHash('sha256').update(canonicalJson(value)).digest('hex')}`;
}
