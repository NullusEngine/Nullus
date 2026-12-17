import { ControlFailure } from './errors.js';

export function options(args:string[],allowed:string[]):Map<string,string> {
  const result=new Map<string,string>();
  for(let i=0;i<args.length;i+=2){const name=args[i],value=args[i+1];if(!name||!value||!allowed.includes(name)||result.has(name))throw new ControlFailure('InvalidSchema','Invalid or duplicate command-line option.');result.set(name,value);}
  return result;
}
export function required(values:Map<string,string>,key:string):string {const value=values.get(key);if(!value)throw new ControlFailure('InvalidSchema',`Required option: ${key}.`);return value;}
export function portOf(value:string,allowZero=false):number {if(!/^\d{1,5}$/.test(value)||Number(value)>65535||(!allowZero&&Number(value)<1))throw new ControlFailure('InvalidSchema','Invalid local port.');return Number(value);}
