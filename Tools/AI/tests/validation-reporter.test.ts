import {test} from 'node:test';
import assert from 'node:assert/strict';
import {spawnSync} from 'node:child_process';
import {randomUUID} from 'node:crypto';
import {readFileSync} from 'node:fs';
import {join} from 'node:path';
import {pathToFileURL} from 'node:url';
import {packageRoot,temporary} from './helpers.js';

test('validation artifacts retain real failures and counts without test output, keys or signature values',async()=>{
  const directory=temporary(),marker='private-test-marker-'+randomUUID();
  try{
    const reporter=pathToFileURL(join(packageRoot,'scripts/validation-reporter.mjs')).href;
    const {validationRecord}=await import(reporter);
    assert.equal(validationRecord({type:'test:diagnostic',data:{message:marker}}),null);
    const encoded=JSON.stringify(validationRecord({type:'test:fail',data:{name:marker,file:'/test/authority.test.js',line:12,column:3,nesting:0,details:{duration_ms:1,error:{message:marker,actual:marker,expected:marker,stack:marker}}}}));
    assert.equal(encoded.includes(marker),false);assert.equal(JSON.parse(encoded).status,'Failed');
    const output=join(directory.root,'results.jsonl'),env:NodeJS.ProcessEnv={NULLUS_REPORTER_TEST_SECRET:marker};
    for(const key of ['SystemRoot','WINDIR','TEMP','TMP'])if(process.env[key])env[key]=process.env[key];
    const processResult=spawnSync(process.execPath,['--test','--test-reporter='+reporter,'--test-reporter-destination='+output,join(packageRoot,'dist/tests/fixtures/reporter-cases.js')],{cwd:packageRoot,env,encoding:'utf8',timeout:20000,windowsHide:true});
    assert.equal(processResult.status,1,'The deliberately failing fixture must retain a failing exit code.');
    const text=readFileSync(output,'utf8');assert.equal((text+processResult.stdout+processResult.stderr).includes(marker),false);
    const records=text.trim().split('\n').map(line=>JSON.parse(line));
    assert.ok(records.some(record=>record.type==='test'&&record.status==='Failed'));
    const summary=records.findLast(record=>record.type==='summary');
    assert.equal(summary.success,false);assert.equal(summary.total,2);assert.equal(summary.passed,1);assert.equal(summary.failed,1);
  }finally{directory.cleanup();}
});
