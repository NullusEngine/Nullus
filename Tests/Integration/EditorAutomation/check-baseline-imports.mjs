// Read-only PE dependency check for an explicitly supplied test installation.
// It neither launches nor patches any module. System DLL imports are excluded.
import {readFileSync,readdirSync,writeFileSync,existsSync} from 'node:fs';
import {resolve,join} from 'node:path';
const root=resolve(process.argv[2]??'tmp/ai-p102-editor-build/install');
function pe(path){const b=readFileSync(path),p=b.readUInt32LE(0x3c),o=p+24,plus=b.readUInt16LE(o)===0x20b,table=o+b.readUInt16LE(p+20),sections=[];
 for(let i=0;i<b.readUInt16LE(p+6);i++){const at=table+i*40;sections.push({rva:b.readUInt32LE(at+12),size:Math.max(b.readUInt32LE(at+8),b.readUInt32LE(at+16)),offset:b.readUInt32LE(at+20)});}
 const offset=rva=>{const s=sections.find(s=>rva>=s.rva&&rva<s.rva+s.size);if(!s)throw Error('Invalid PE RVA');return s.offset+rva-s.rva;};
 const string=rva=>{const at=offset(rva);return b.toString('ascii',at,b.indexOf(0,at));};const directory=o+(plus?112:96),exports=new Set(),imports=[];const exp=b.readUInt32LE(directory);
 if(exp){const at=offset(exp),count=b.readUInt32LE(at+24),names=offset(b.readUInt32LE(at+32));for(let i=0;i<count;i++)exports.add(string(b.readUInt32LE(names+i*4)));}
 const imp=b.readUInt32LE(directory+8);if(imp){let at=offset(imp);while(b.readUInt32LE(at+12)){const name=string(b.readUInt32LE(at+12));let thunk=offset(b.readUInt32LE(at)||b.readUInt32LE(at+16)),symbols=[];
   while(plus?b.readBigUInt64LE(thunk):b.readUInt32LE(thunk)){const value=plus?b.readBigUInt64LE(thunk):BigInt(b.readUInt32LE(thunk));if(!(value&(plus?0x8000000000000000n:0x80000000n)))symbols.push(string(Number(value)+2));thunk+=plus?8:4;}imports.push({name,symbols});at+=20;}}
 return {exports,imports};}
const files=new Map(readdirSync(root).filter(n=>/\.(exe|dll)$/i.test(n)).map(n=>[n.toLowerCase(),n])),modules=new Map();for(const[key,file]of files)modules.set(key,pe(join(root,file)));
const missing=[];for(const[name,module]of modules)for(const imp of module.imports){const target=modules.get(imp.name.toLowerCase());if(target)for(const symbol of imp.symbols)if(!target.exports.has(symbol))missing.push({module:name,dependency:imp.name,symbol});}
const unknown=[...new Set([...modules.values()].flatMap(m=>m.imports.map(i=>i.name)).filter(n=>!modules.has(n.toLowerCase())&&!/^api-ms-|^ext-ms-/i.test(n)&&!existsSync(join(process.env.SystemRoot??'C:/Windows','System32',n))))];
const report={root,modules:modules.size,missing,unresolvedDlls:unknown};if(process.argv[3])writeFileSync(process.argv[3],JSON.stringify(report,null,2)+'\n');process.stdout.write(JSON.stringify(report,null,2)+'\n');process.exitCode=missing.length||unknown.length?1:0;
