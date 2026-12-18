/* Shipped JS in the existing local DOM harness. Not Win32 rendering. */
'use strict';
const assert=require('node:assert/strict');
const {simulate,base}=require('../tests/r11_player_js.cjs');
(async ()=>{
  let {get,calls}=await simulate({...base,overlay_opacity:80,hud_scale:115,auto_hide_menus:false});
  assert.equal(get('opacity_value').textContent,'80%');assert.equal(get('scale_value').textContent,'115%');
  get('overlay_opacity').value='61'; get('overlay_opacity').oninput();
  assert.equal(get('opacity_value').textContent,'61%');assert.equal(calls.length,1);
  await get('overlay_opacity').onchange();
  assert.deepEqual(calls.at(-1),{op:'display-prefs',overlay_opacity:61,hud_scale:115,auto_hide_menus:false,revision:'1'});
  await get('displayDefaults').onclick();
  assert.deepEqual(calls.at(-1),{op:'display-prefs',overlay_opacity:95,hud_scale:100,auto_hide_menus:true,revision:'1'});
  ({get,calls}=await simulate({...base,running:true}));
  for(const id of ['overlay_opacity','hud_scale','auto_hide_menus','displayDefaults']) assert.equal(get(id).disabled,true);
  const before=calls.length;await get('displayDefaults').onclick();assert.equal(calls.length,before);
  console.log('PASS R15: slider label, bounded save payload, reset defaults, no changes during guide.');
})().catch(e=>{console.error(e);process.exitCode=1;});
