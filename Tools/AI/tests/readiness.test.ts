import {test} from 'node:test';
import assert from 'node:assert/strict';
import {spawnSync} from 'node:child_process';
import {resolve} from 'node:path';
import {validate} from '../src/validation.js';

test('native Ready requires uploaded UI fonts even with an empty scene resource queue',()=>{
  const binary=process.env.NULLUS_CPP_AUTH_PROBE??resolve(process.platform==='win32'?'../../tmp/ai-p102-cpp-tests/Release/NullusAutomationProbe.exe':'../../tmp/ai-p102-cpp-tests/NullusAutomationProbe');
  const facts={connected:true,projectLoaded:true,servicesReady:true,sceneLoaded:true,rendererAvailable:true,windowShown:true,hasPendingResources:false,hasBlockingResources:false,uiFontAtlasReady:false,pendingResources:0};
  function snapshot(overrides:Partial<typeof facts>={}){
    const result=spawnSync(binary,[],{input:JSON.stringify({command:'readiness',facts:{...facts,...overrides}})+'\n',encoding:'utf8',timeout:10000,windowsHide:true});
    assert.equal(result.status,0,result.stderr);const output=JSON.parse(result.stdout);assert.equal(output.ok,true);return validate('EditorReadiness',output.readiness);
  }
  const missing=snapshot();assert.equal(missing.state,'Degraded');assert.equal(missing.resourcesReady,false);assert.equal(missing.pendingResources,0);assert.ok(missing.reasons.includes('UiFontAtlasUnavailable'));
  const complete=snapshot({uiFontAtlasReady:true});assert.equal(complete.state,'Ready');assert.equal(complete.resourcesReady,true);assert.deepEqual(complete.reasons,[]);
  assert.equal(snapshot({hasBlockingResources:true,pendingResources:1}).state,'Loading');
  assert.equal(snapshot({connected:false}).state,'Starting');
});
