import { readFileSync } from 'node:fs';
import { Ajv2020 } from 'ajv/dist/2020.js';
import type { ContractTypes } from './contracts.generated.js';
import { ControlFailure } from './errors.js';

export const MAX_MESSAGE_BYTES = 64 * 1024;
export const MAX_DEPTH = 32;
const schema = JSON.parse(readFileSync(new URL('../../contracts/v2/control.schema.json', import.meta.url), 'utf8')) as { $id: string; $defs: Record<string, object> };
export const contractSchema = schema;
// Project only reachable definitions. Keep recursive JsonValue as a standard
// local $defs reference instead of infinitely expanding it for tools/list.
export function toolInputSchema(name: keyof ContractTypes): Record<string, unknown> & { type: 'object' } {
  const definitions:Record<string,unknown>={};
  const visit=(value:unknown):void=>{
    if(Array.isArray(value)){for(const child of value)visit(child);return;}
    if(!value||typeof value!=='object')return;
    for(const [key,child]of Object.entries(value)){
      if(key==='$ref'&&typeof child==='string'){
        const definition=child.replace('#/$defs/','');
        if(!child.startsWith('#/$defs/')||!schema.$defs[definition])throw new Error('Unexpected tool schema reference.');
        if(!Object.hasOwn(definitions,definition)){definitions[definition]=schema.$defs[definition];visit(schema.$defs[definition]);}
      }else visit(child);
    }
  };
  const definition=schema.$defs[name] as Record<string,unknown>;
  if(definition.type!=='object')throw new Error('Tool input must be an object schema.');
  visit(definition);
  return {...definition,type:'object',$defs:definitions};
}
const ajv = new Ajv2020({ strict: true, allErrors: false, validateFormats: true, coerceTypes: false, removeAdditional: false, useDefaults: false });
ajv.addFormat('date-time', (value: string) => {
  if (!/^\d{4}-\d{2}-\d{2}T\d{2}:\d{2}:\d{2}\.\d{3}Z$/.test(value)) return false;
  const millis = Date.parse(value);
  return Number.isFinite(millis) && new Date(millis).toISOString() === value;
});
ajv.addSchema(schema);
const validators = new Map(Object.keys(schema.$defs).map(name => [name, ajv.compile({ $ref: `${schema.$id}#/$defs/${name}` })]));

export function checkShape(value: unknown, depth = 0): void {
  if (depth > MAX_DEPTH) throw new ControlFailure('InvalidSchema', 'JSON nesting exceeds the supported limit.');
  if (typeof value === 'number' && !Number.isFinite(value)) throw new ControlFailure('InvalidSchema', 'Non-finite numbers are not supported.');
  // RFC 8785 / I-JSON cannot canonicalize lone UTF-16 surrogates.
  if (typeof value === 'string' && !value.isWellFormed()) throw new ControlFailure('InvalidSchema', 'Invalid Unicode scalar sequence.');
  if (Array.isArray(value)) {
    if (value.length > 1024) throw new ControlFailure('InvalidSchema', 'JSON array exceeds the supported limit.');
    for (const child of value) checkShape(child, depth + 1);
  } else if (value && typeof value === 'object') {
    if (Object.getPrototypeOf(value) !== Object.prototype && Object.getPrototypeOf(value) !== null)
      throw new ControlFailure('InvalidSchema', 'Only JSON objects are supported.');
    const entries = Object.entries(value);
    if (entries.length > 256) throw new ControlFailure('InvalidSchema', 'JSON object exceeds the supported limit.');
    for (const [key, child] of entries) { checkShape(key, depth + 1); checkShape(child, depth + 1); }
  } else if (value !== null && !['string', 'number', 'boolean'].includes(typeof value)) {
    throw new ControlFailure('InvalidSchema', 'Only JSON values are supported.');
  }
}
export function validate<K extends keyof ContractTypes>(name: K, value: unknown): ContractTypes[K] {
  checkShape(value);
  const validator = validators.get(name);
  if (!validator?.(value)) throw new ControlFailure('InvalidSchema', `Invalid ${name} contract.`);
  return value as ContractTypes[K];
}
export function parseMessage(bytes: Buffer): unknown {
  if (bytes.length > MAX_MESSAGE_BYTES) throw new ControlFailure('RequestTooLarge', 'Request exceeds 65536 bytes.');
  let value: unknown;
  let text:string;
  try { text=new TextDecoder('utf-8', { fatal: true }).decode(bytes);value = JSON.parse(text); }
  catch { throw new ControlFailure('InvalidSchema', 'Invalid UTF-8 JSON message.'); }
  checkShape(value);
  // JSON.parse validates syntax but accepts duplicate keys. I-JSON/JCS requires
  // uniqueness, including differently escaped spellings of the same key.
  const stack:Array<Set<string>|null>=[];const expectsKey:boolean[]=[];
  for(let i=0;i<text.length;i++){
    const char=text[i];
    if(char==='{'||char==='['){stack.push(char==='{'?new Set():null);expectsKey.push(char==='{');}
    else if(char==='}'||char===']'){stack.pop();expectsKey.pop();}
    else if(char===','){if(stack.at(-1))expectsKey[expectsKey.length-1]=true;}
    else if(char==='"'){
      const start=i;for(i++;i<text.length;i++){if(text[i]==='\\'){i++;continue;}if(text[i]==='"')break;}
      const keys=stack.at(-1);
      if(keys&&expectsKey.at(-1)){const key=JSON.parse(text.slice(start,i+1)) as string;if(keys.has(key))throw new ControlFailure('InvalidSchema','Duplicate JSON object keys are forbidden.');keys.add(key);expectsKey[expectsKey.length-1]=false;}
    }
  }
  return value;
}
export function assertDeadline(deadline: string, now = Date.now()): void {
  validate('Timestamp', deadline);
  if (Date.parse(deadline) <= now) throw new ControlFailure('DeadlineExceeded', 'The request deadline has expired.');
  if (Date.parse(deadline) - now > 24 * 60 * 60 * 1000)
    throw new ControlFailure('InvalidSchema', 'Request deadlines cannot exceed 24 hours.');
}
