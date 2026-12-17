import {test} from 'node:test';
const secret=process.env.NULLUS_REPORTER_TEST_SECRET;
if(!secret)throw new Error('Controlled reporter fixture requires its test marker.');
test('passing '+secret,t=>{console.log(secret);console.error(secret);t.diagnostic(secret);});
test('failing '+secret,()=>{throw Object.assign(new Error(secret),{code:secret,actual:{privateKey:secret},expected:{signature:secret}});});
