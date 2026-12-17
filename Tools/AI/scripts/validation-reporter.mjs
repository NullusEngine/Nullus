// Public validation artifacts contain locations and outcomes, never assertion
// values, test stdout/stderr, diagnostics, credentials or signed payloads.
import {createHash} from 'node:crypto';

const number=value=>Number.isFinite(value)&&value>=0?value:0;
const location=value=>{
  const file=String(value??'').replaceAll('\\','/').split('/').at(-1);
  return /^[a-zA-Z0-9_-]+(?:\.test)?\.js$/.test(file??'')?file:null;
};
export function validationRecord(event){
  const data=event.data??{};
  if(event.type==='test:pass'||event.type==='test:fail'){
    const file=location(data.file),line=number(data.line);
    return {type:'test',testId:createHash('sha256').update(JSON.stringify([file,line,number(data.nesting),data.name])).digest('hex'),file,line,column:number(data.column),nesting:number(data.nesting),status:event.type==='test:pass'?'Passed':'Failed',durationMs:number(data.details?.duration_ms)};
  }
  if(event.type==='test:summary'&&data.file===undefined){
    const c=data.counts??{};
    return {type:'summary',success:data.success===true,total:number(c.tests),passed:number(c.passed),failed:number(c.failed),cancelled:number(c.cancelled),skipped:number(c.skipped),todo:number(c.todo),durationMs:number(data.duration_ms)};
  }
  return null;
}
export default async function*(events){
  for await(const event of events){const record=validationRecord(event);if(record)yield JSON.stringify(record)+'\n';}
}
