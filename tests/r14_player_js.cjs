/* Real shipped JS, dependency-free limited DOM; fake server strictly records requests. */
'use strict';
const assert=require('node:assert/strict');
const fs=require('node:fs'),path=require('node:path');
const {simulate,base,row}=require('./r11_player_js.cjs');
const html=fs.readFileSync(path.join(__dirname,'../learner/player_ui/index.html'),'utf8');
const js=fs.readFileSync(path.join(__dirname,'../learner/player_ui/player.js'),'utf8');
assert.ok(!html.includes('启动手动试跑')&&!js.includes('启动手动试跑'));
assert.match(html,/<button id="adminLaunch"[^>]*class="primary"[^>]*>管理员启动引导 →<\/button>/);
(async()=>{
  const msg='最近 24 小时的本机诊断（历史记录，非当前状态）：系统拒绝采集。';
  let {get,calls}=await simulate({...base,candidate:true,manual_only:true,diagnostic_warning:msg});
  assert.ok(!calls.some(c=>c.op.startsWith('start')));
  assert.equal(get('adminLaunch').hidden,false); assert.equal(get('adminLaunch').disabled,false);
  assert.equal(get('start').textContent,'普通启动（无弹窗/窗口测试）');
  assert.equal(get('diagnosticWarning').textContent,msg); assert.match(get('explain').textContent,/F9 手动/);
  await get('adminLaunch').onclick(); assert.deepEqual(calls.at(-1),{op:'start-elevated',part:2,revision:'1'});
  await get('start').onclick(); assert.deepEqual(calls.at(-1),{op:'start',part:2,revision:'1'});
  ({get,calls}=await simulate({...base,scope:'demo',diagnostic_warning:msg})); // even stale flags cannot request UAC
  assert.equal(get('start').textContent,'启动合成演示 →');assert.equal(get('diagnosticWarning').hidden,true);
  assert.equal(get('adminLaunch').hidden,true);assert.equal(get('elevation').hidden,true);
  const before=calls.length;await get('adminLaunch').onclick();await get('startElevated').onclick();assert.equal(calls.length,before);
  await get('start').onclick();assert.equal(calls.at(-1).op,'start');
  for(const state of [
    {...base,candidate:true,primary_elevated:false,can_request_elevation:false},
    {...base,bvid:'BVother',primary_elevated:false,can_request_elevation:true},
  ]) {
    ({get,calls}=await simulate(state));
    assert.equal(get('adminLaunch').hidden,true);
    assert.equal(get('start').textContent,'启动跑图引导 →'); await get('start').onclick(); assert.equal(calls.at(-1).op,'start');
  }
  ({get}=await simulate({...base,parts:[{...row,available:false}]}));assert.equal(get('adminLaunch').disabled,true);
  console.log('PASS R14 primary explicit elevated vs secondary ordinary, scoped OS/source, manual opt-in wording, stale demo flags cannot request UAC.');
})().catch(e=>{console.error(e);process.exitCode=1;});
