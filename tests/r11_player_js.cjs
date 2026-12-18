/* Dependency-free behavior test of the shipped script. This DOM stand-in does not test rendered pixels. */
'use strict';
const fs=require('node:fs'), path=require('node:path'), vm=require('node:vm'), assert=require('node:assert/strict');
const src=fs.readFileSync(path.join(__dirname,'../learner/player_ui/player.js'),'utf8');
const groups={chest:407,oculus:145,wingdrop:42,mora:113,spincrystal:18};
const row={number:2,label:'P02',title:'路线',region:'测试',duration:'',counts:{},realms:[],available:true,
  markable:true,total:1,remaining:1,completed:0,skipped:0};
const base={revision:'1',scope:'real',bvid:'BV1BMgj6MEz4',parts:[row],current:2,warning:'',auto:'off',preview:false,
  running:false,theme:'itto',can_request_elevation:true,primary_elevated:true,can_reset_official:true,sound_cue:true,
  official_progress:{total:725,completed:2,categories:Object.fromEntries(Object.entries(groups).map(([k,v])=>[k,
    {total:v,completed:k==='chest'?2:0,remaining:v-(k==='chest'?2:0)}]))}};
const tick=()=>new Promise(resolve=>setImmediate(resolve));
class Node {
  constructor(tag){this.tag=tag; this.children=[];this.dataset={};this.value='';this.style={};this.hidden=false;
    this.attrs={};this.events={};this.open=false;
    this.classList={toggle:()=>{},add:()=>{},remove:()=>{}};}
  set textContent(value){this.children=[value];}
  get textContent(){return this.children.map(x=>x instanceof Node?x.textContent:String(x)).join('');}
  append(...v){this.children.push(...v);}
  prepend(...v){this.children.unshift(...v);}
  replaceChildren(...v){this.children=v;}
  setAttribute(k,v){this.attrs[k]=v;}
  addEventListener(k,f){this.events[k]=f;}
  showModal(){this.open=true;}
  close(){this.open=false;this.events.close?.();}
  querySelector(){return null;}
  contains(){return false;}
}
async function simulate(state){
  const els=new Map(), get=k=>{if(!els.has(k))els.set(k,new Node('div'));return els.get(k);}, calls=[];
  const doc={getElementById:get,body:new Node('body'),querySelectorAll:()=>[],querySelector:()=>null,
    createElement:t=>new Node(t), createElementNS:(_,t)=>new Node(t), addEventListener:()=>{}};
  vm.runInNewContext(src,{document:doc, location:{hash:'#demo-session'},sessionStorage:{setItem:()=>{}},
    history:{replaceState:()=>{}},window:{addEventListener:()=>{}},clearTimeout:()=>{},setTimeout:()=>{},
    setInterval:()=>{},fetch:async(url,opts)=>{
      const action=JSON.parse(opts.body);calls.push(action);
      assert.equal(url,'/api');assert.equal(opts.headers['X-TG-Session'],'demo-session');
      const result=action.op==='prepare-official-reset'?{confirm:'one-use',count:2}:state;
      return {status:200,ok:true,json:async()=>result};
    }});
  await tick(); await tick(); return {get,calls};
}
module.exports={simulate,base,row};
if(require.main===module)(async()=>{
  let {get,calls}=await simulate(base);
  assert.equal(get('ushiMood').src,'/ushi_happy.png');
  const tiles=get('categoryCards').children;
  assert.deepEqual(tiles.map(t=>t.children[0].textContent),['宝箱','冰神瞳','影生翼滴','摩拉','玉帛']);
  assert.deepEqual(tiles.map(t=>t.children[2].max),[407,145,42,113,18]);
  assert.equal(tiles[0].children[2].attrs['aria-label'],'宝箱：已收集 2，共 407，剩余 405');
  assert.equal(get('adminLaunch').hidden,false); assert.equal(get('adminLaunch').disabled,false);
  assert.equal(get('resetOfficial').disabled,false); await get('resetOfficial').onclick();assert.equal(get('officialConfirm').open,true);
  assert.equal(calls.at(-1).op,'prepare-official-reset'); await get('officialSubmit').onclick();
  assert.deepEqual(calls.at(-1),{op:'reset_official',confirm:'one-use',revision:'1'});
  assert.equal(get('navigation_mode').value,'up_graph');get('navigation_mode').value='terrain_guess';await get('navigation_mode').onchange();
  assert.deepEqual(calls.at(-1),{op:'navigation-mode',navigation_mode:'terrain_guess',revision:'1'});
  assert.equal(get('sound_cue').checked,true);get('sound_cue').checked=false; await get('sound_cue').onchange();
  assert.deepEqual(calls.at(-1),{op:'sound-cue',sound_cue:false,revision:'1'});
  ({get}=await simulate({...base,can_request_elevation:false,can_reset_official:false,official_progress:null,
    parts:[{...row,available:false,total:0,remaining:0}]}));
  assert.equal(get('ushiMood').src,'/ushi_sleepy.png'); assert.equal(get('collection').hidden,true);
  assert.equal(get('adminLaunch').hidden,true);assert.equal(get('resetOfficial').disabled,true);
  ({get}=await simulate({...base,running:true,parts:[{...row,completed:1,remaining:0}]}));
  assert.equal(get('ushiMood').src,'/ushi_celebrate.png'); assert.equal(get('adminLaunch').hidden,true);
  assert.equal(get('navigation_mode').disabled,true);assert.equal(get('resetOfficial').disabled,true); assert.equal(get('sound_cue').disabled,true);
  ({get}=await simulate({...base,scope:'demo',can_request_elevation:false}));
  assert.equal(get('collection').hidden,true); assert.equal(get('adminLaunch').hidden,true);
  const extra={total:3,completed:1,categories:{future_jewel:{total:3,completed:1,remaining:2}}};
  ({get}=await simulate({...base,official_progress:extra}));
  assert.equal(get('categoryCards').children[0].children[0].textContent,'future_jewel');
  console.log('PASS shipped JS: three mood states, 5 true totals, accessible remainder, official-only generic cards, reset confirm contract, sound and admin visibility (DOM behavior, not pixel rendering).');
})().catch(e=>{console.error(e);process.exitCode=1;});
