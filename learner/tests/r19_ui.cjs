/* Actual JS, offline Node DOM stand-in. The only permitted fetch is simulated /api.
   No external anchor click, no native process and no browser pixels. */
'use strict';
const assert = require('node:assert/strict');
const fs = require('node:fs');
const path = require('node:path');
const {simulate,base,row} = require('../../tests/r11_player_js.cjs');
const html = fs.readFileSync(path.resolve(__dirname,'../player_ui/index.html'),'utf8');
const keys = ['chest','oculus','investigate','wingdrop','button','blueprint','mora','spincrystal','teleport'];
const url = n => 'https://www.bilibili.com/video/BV1BMgj6MEz4?p='+n;
assert.match(html,/<a id="videoLink" target="_blank" rel="noopener noreferrer" referrerpolicy="no-referrer" hidden>/);
assert.ok(html.indexOf('class="hero"') < html.indexOf('id="quickPrefs"') && html.indexOf('id="quickPrefs"') < html.indexOf('id="collection"'));
for(const id of ['auto','autoNote','quickAuto','quickAutoNote','allow_capture','quickCapture','show_part_chain','quickChain','start','stop','adminLaunch']) {
  assert.equal(html.split('id="'+id+'"').length,2,id);
}
(async()=>{
  const counts = Object.fromEntries(keys.map(k=>[k,1]));
  const state = {...base,manual_only:false,anchor_verified:true,allow_capture:false,show_part_chain:true,
    parts:[{...row,counts,video_url:url(2)},{...row,number:3,video_url:url(3)}]};
  let {get,calls} = await simulate(state);
  assert.equal(get('videoLink').href,url(2));
  assert.equal(get('videoLink').hidden,false);
  const cards = get('cards').children[0].children;
  const tags = cards[0].children[0].children[2];
  assert.deepEqual(tags.children.map(e=>e.children[0].src),keys.map(k=>'/pin_'+k+'.png'));
  assert.equal(get('categoryCards').children[0].children[0].children[0].src,'/pin_chest.png');
  cards[1].children[0].onclick(); assert.equal(get('videoLink').href,url(3));
  assert.equal(calls.length,1); // Selecting a different P never opens or fetches its video.
  for (const [main,quick,initial] of [['allow_capture','quickCapture',false],['show_part_chain','quickChain',true]]) {
    assert.equal(get(main).checked,initial);assert.equal(get(quick).checked,initial);
    for (const key of [quick,main]) {
      const value = !get(key).checked;
      get(key).checked = value;
      const waiting = get(key).onchange(); // Both visible surfaces mirror the initiating control immediately.
      assert.equal(get(main).checked,value); assert.equal(get(quick).checked,value);
      assert.equal(get(main).disabled,true); assert.equal(get(quick).disabled,true);
      state[main] = value; await waiting; // Simulated native-confirmed response.
      assert.equal(calls.at(-1).op,'display-prefs'); assert.equal(calls.at(-1)[main],value);
      assert.equal(get(main).checked,value); assert.equal(get(quick).checked,value);assert.equal(get(quick).disabled,false);
    }
  }
  for (const [key,value] of [['quickAuto','core'],['auto','all']]) {
    get(key).value = value;
    const waiting = get(key).onchange();
    assert.equal(get('auto').value,value);assert.equal(get('quickAuto').value,value);
    assert.equal(get('auto').disabled,true);
    state.auto = value; await waiting;
    assert.equal(calls.at(-1).op,'settings');assert.equal(calls.at(-1).auto,value);
    assert.equal(get('quickAuto').disabled,false);
  }
  for (const extra of [{manual_only:true},{anchor_verified:false},{running:true},{scope:'demo'}]) {
    ({get,calls} = await simulate({...state,...extra}));
    assert.equal(get('auto').disabled,true);assert.equal(get('quickAuto').disabled,true);
    const n = calls.length;
    for (const k of ['auto','quickAuto']) await get(k).onchange();
    assert.equal(calls.length,n);
    if (extra.running) for (const k of ['allow_capture','quickCapture','show_part_chain','quickChain']) {
      assert.equal(get(k).disabled,true); await get(k).onchange();assert.equal(calls.length,n);
    }
    if(extra.scope==='demo'){assert.equal(get('videoLink').hidden,true);assert.equal(get('videoLink').href,undefined);}
  }
  console.log('PASS R19 offline DOM: real icon paths, selection-specific link, demo exclusion, mirrored controls both directions, save arguments, running/verified gates.');
})().catch(e=>{console.error(e);process.exitCode=1;});
