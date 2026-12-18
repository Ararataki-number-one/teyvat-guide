'use strict';
(() => {
  const $ = id => document.getElementById(id);
  const all = selector => [...document.querySelectorAll(selector)];
  const names = {chest:'宝箱', oculus:'冰神瞳', wingdrop:'影生翼滴', button:'纽扣',
    blueprint:'蓝图', mora:'摩拉', investigate:'调查', spincrystal:'玉帛', other:'其他', teleport:'传送锚点', realm:'影域'};
  const officialOrder = ['chest','oculus','wingdrop','mora','spincrystal'];
  let officialTicket;
  let session = location.hash.slice(1);
  try {
    if (session) sessionStorage.setItem('tg5', session);
    else session = sessionStorage.getItem('tg5');
    history.replaceState(null, '', '/');
  } catch (_) { /* A browser with storage disabled may still use this tab. */ }
  let state, chosen, filter = 'all', grouped = false, busy = false, noticeTimer, confirmation;
  const pp = n => 'P' + String(n).padStart(2,'0');
  const result = row => row.available && row.total > 0 && row.remaining === 0;
  const status = row => !row.available ? row.reason : !row.total ? '无收集点' : result(row) ? '已清完' :
    !row.completed && !row.skipped ? '未开始' : '还剩 ' + row.remaining + ' 个' + (row.skipped ? ' · 含跳过 ' + row.skipped : '');
  const selected = () => state.parts.find(p => p.number === chosen);

  function el(tag, cls, text) {
    const e = document.createElement(tag);
    if (cls) e.className = cls;
    if (text !== undefined) e.textContent = text;
    return e;
  }
  function icon(key) {
    if (['chest','oculus','investigate','wingdrop','button','blueprint','mora','spincrystal','teleport'].includes(key)) {
      const image = el('img','pin-art');
      image.src = '/pin_' + key + '.png';
      image.alt = ''; image.width = image.height = 24;
      return image;
    }
    const svg = document.createElementNS('http://www.w3.org/2000/svg','svg');
    svg.setAttribute('class','ic'); svg.setAttribute('aria-hidden','true');
    const use = document.createElementNS(svg.namespaceURI,'use');
    use.setAttribute('href','#i-' + (['chest','oculus','button','wingdrop','blueprint','realm',
      'mora','spincrystal','check','time','pin','go','flame'].includes(key) ? key : 'other'));
    svg.append(use);
    return svg;
  }
  function toast(msg, target) {
    clearTimeout(noticeTimer);
    const dest = $('toast');
    (document.querySelector('dialog[open]') || document.body).append(dest);
    dest.textContent = msg;
    if (target) {
      const go = el('button','', '接着去 ' + pp(target.number) + ' →');
      go.title = '选中' + target.label + '，不启动引导';
      go.onclick = () => {
        if (busy || state.running) return;
        if ($('info').open) $('info').close();
        dest.hidden = true;
        goTo(target);
      };
      dest.append(go);
    }
    dest.hidden = false;
    noticeTimer = setTimeout(() => {
      if (!dest.matches(':focus-within')) dest.hidden = true;
    }, target ? 7500 : 4800);
  }
  async function call(op, fields={}, keepalive=false) {
    if (!session) throw Error('请用启动器打开本机页面。');
    const data = {op, ...fields};
    if (!['catalog','state','ping','bye'].includes(op)) data.revision = state.revision;
    let response;
    try {
      response = await fetch('/api', {method:'POST', credentials:'omit', cache:'no-store', keepalive,
        headers:{'Content-Type':'application/json', 'X-TG-Session':session}, body:JSON.stringify(data)});
    } catch (_) { throw Error('本机启动器已断开。请重新打开软件。'); }
    if (response.status === 403) throw Error('此页面已过期，请从启动器重新打开。');
    const payload = await response.json();
    if (!response.ok) throw Error(payload.error || '操作未完成，请刷新后再试。');
    return payload;
  }
  async function run(fn) {
    if (busy) { toast('请等待当前操作完成。'); return; }
    busy = true;
    $('main').setAttribute('aria-busy', 'true');
    try { await fn(); }
    catch (e) {
      if (state) { syncSettings(); toast(e.message); }
      else { $('warning').textContent = e.message; $('warning').hidden = false; $('summary').textContent = '未能连接本机'; }
    } finally {
      busy = false;
      $('main').setAttribute('aria-busy', 'false');
    }
  }
  function choose(n) {
    chosen = state.running && state.active_part ? state.active_part : n;
    n = chosen;
    for (const e of all('.card')) {
      const hit = +e.dataset.part === n;
      e.classList.toggle('active', hit);
      e.querySelector('.choose').setAttribute('aria-pressed', String(hit));
    }
    const p = selected();
    const link = $('videoLink');
    // Only Python's fully validated, constructed player-link is projected into the card.
    link.hidden = state.scope !== 'real' || !p.video_url;
    if (link.hidden) { if (link.href) link.removeAttribute('href'); }
    else { link.href = p.video_url; link.textContent = '看 ' + pp(p.number) + ' 视频 ↗'; }
    $('badge').textContent = pp(p.number);
    $('selected').textContent = p.label;
    $('detail').textContent = state.running ? (!state.active_part ? '正在预览采集框，5 秒后结束' :
      (state.stopping ? '正在保存本次进度…' : '引导运行中 · 从 ' + pp(p.number) + ' 启动 · F9 标记')) :
      (p.available ? status(p) + (state.scope === 'demo' ? ' · 合成演示' :
        ' · ' + (state.auto === 'off' ? '手动 F9' : '自动标记 · ' + (state.auto === 'core' ? '基础' : '全部'))) :
        (p.reason === '仅标题' ? '需要实录路线和地图' : p.reason));
    $('risk').hidden = !(state.r5_p02 && p.number === 2 && p.available);
    $('risk').textContent = $('risk').hidden ? '' : '注意：01:15 附近轨迹与校准样本不符';
    $('connect').hidden = p.available || state.scope === 'demo' || state.running;
    const start = $('start');
    start.hidden = state.running && Boolean(state.active_part);
    start.disabled = state.running || !p.available;
    const primaryAdmin = state.scope === 'real' && state.can_request_elevation && state.primary_elevated;
    start.classList.toggle('primary', !primaryAdmin);
    start.textContent = state.running ? '预览中' : state.scope === 'demo' ? '启动合成演示 →' :
      primaryAdmin ? '普通启动（无弹窗/窗口测试）' : '启动跑图引导 →';
    if (!state.running && state.scope !== 'demo' && !primaryAdmin) start.prepend(icon('flame'));
    start.title = start.disabled ? $('detail').textContent : '普通启动 ' + pp(p.number) + '，不请求提升权限';
    const admin = $('adminLaunch');
    admin.hidden = state.running || !primaryAdmin;
    admin.disabled = start.disabled || !primaryAdmin;
    $('startElevated').disabled = start.disabled || state.scope === 'demo' || !state.can_request_elevation;
    $('stop').hidden = !start.hidden;
    $('stop').disabled = !state.can_stop;
    $('stop').textContent = state.stopping ? '正在停止…' : state.can_stop ? '⏹ 停止引导' : '请从托盘退出';
  }
  function pendingPart() {
    // Resume the native saved P if unfinished. Otherwise select the first
    // unfinished chapter in the normal order, independent of grouping/search.
    const unfinished = state.parts.filter(p=>p.available && p.remaining > 0);
    return unfinished.find(p=>p.number === state.current) || unfinished[0];
  }
  $('next').onclick = () => { if (state) goTo(pendingPart()); };
  function goTo(target) {
    if (!target || busy || state.running) return;
    filter = 'all';
    $('keyword').value = '';
    chosen = target.number;
    draw();
    const button = document.querySelector('.card.active .choose');
    if (button) {
      button.focus({preventScroll:true});
      button.scrollIntoView({block:'center',behavior:'instant'});
    }
  }
  function tag(kind, amount) {
    const e = el('span','tag ' + (Object.hasOwn(names,kind) ? kind : 'other'));
    e.append(icon(kind), (names[kind] || kind) + ' ' + amount);
    return e;
  }
  function card(p) {
    const e = el('article','card');
    e.dataset.part = p.number;
    e.dataset.status = !p.available || !p.total ? 'empty' : result(p) ? 'done' :
      p.completed || p.skipped ? 'doing' : 'fresh';
    const pick = el('button','choose');
    pick.setAttribute('aria-label','选择 P' + p.number + ' ' + p.label);
    pick.title = p.title;
    pick.disabled = state.running;
    pick.onclick = () => choose(p.number);
    const head = el('span','card-head');
    const number = el('span','badge',pp(p.number));
    const duration = el('span','duration');
    if (p.duration) duration.append(icon('time'),p.duration);
    head.append(number, duration);
    const selectMark = el('span','selectmark'); selectMark.append(icon('check'));
    head.append(selectMark);
    const tags = el('span','tags');
    tags.title = p.candidates ? '本集清单中的点位数量' : '原视频标题标注的数量';
    for (const [kind, count] of Object.entries(p.candidates || p.counts)) tags.append(tag(kind,count));
    if (!p.candidates) for (const id of p.realms) tags.append(tag('realm',id));
    if (!tags.children.length) tags.append(el('span','tag other','标题未列数量'));
    const progress = el('span','progress');
    const label = el('span','status',status(p)); if (result(p)) label.classList.add('finished');
    progress.append(label,el('span','ratio',p.available && p.total ? p.completed + ' / ' + p.total : ''));
    const bar = el('progress', (!p.available || !p.total ? 'unknown' : result(p) ? 'finished' : ''));
    bar.max = p.total || 1; bar.value = p.completed;
    if (p.available && p.total) bar.setAttribute('aria-label','P' + p.number + ' 进度');
    else bar.setAttribute('aria-hidden','true');
    pick.append(head,el('strong','place',p.label),tags,progress,bar);
    const controls = el('div','controls');
    const detail = el('button','text',p.available ? '查看清单' : '查看标题');
    detail.setAttribute('aria-label','P' + p.number + ' ' + detail.textContent);
    detail.onclick = () => run(() => showInfo(p));
    detail.disabled = state.running;
    const mark = el('button','mark');
    mark.append(el('span','check'),result(p) ? '已清完' : '整 P 标为完成');
    mark.disabled = state.running || !p.markable || !p.remaining;
    if (result(p)) mark.classList.add('done');
    if (mark.disabled) mark.title = state.running ? '请先停止引导' : !p.markable && p.available ? '本 P 还未通过地图与路线校验' : status(p);
    mark.onclick = () => run(() => askMark(p));
    controls.append(detail,mark); e.append(pick,controls); return e;
  }
  function draw() {
    if (!state) return;
    const normalize = s => s.trim().normalize('NFKC').toLowerCase();
    const needle = normalize($('keyword').value);
    const hit = /^p?0*([1-9][0-9]*)$/.exec(needle);
    const rows = state.parts.filter(p => {
      if (filter === 'done' && !result(p)) return false;
      if (filter === 'pending' && !(p.available && p.remaining > 0)) return false;
      if (hit) return Number(hit[1]) === p.number;
      return normalize(['P' + p.number,p.title,p.region,...Object.keys({...p.counts,...p.candidates}).map(k=>names[k] || k),
        (p.realms.length ? '影域' : '')].join(' ')).includes(needle);
    });
    $('count').textContent = String(rows.length);
    $('empty').hidden = rows.length > 0;
    $('emptyText').textContent = filter !== 'all' && !state.parts.some(p=>p.available) ?
      '还没有已导入的路线，暂时无法筛选进度' : '没有符合条件的分 P';
    const groups = new Map();
    for (const p of rows) {
      const key = grouped ? p.region : '';
      if (!groups.has(key)) groups.set(key, []);
      groups.get(key).push(p);
    }
    const grid = $('cards'); grid.replaceChildren();
    for (const [region, vals] of groups) {
      if (region) {
        const h = el('h3','region'); h.append(icon('pin'),region,el('small','',vals.length + ' P')); grid.append(h);
      }
      const cards = el('div','grid');
      for (const p of vals) cards.append(card(p));
      grid.append(cards);
    }
    for (const b of all('[data-filter]')) b.setAttribute('aria-pressed',String(b.dataset.filter === filter));
    $('group').setAttribute('aria-pressed',String(grouped));
    if (!state.running && rows.length && !rows.some(p=>p.number === chosen)) chosen = rows[0].number;
    choose(chosen);
  }
  function syncSettings() {
    $('theme').value = state.theme;
    $('auto').value = state.auto;
    $('auto').disabled = state.scope === 'demo' || state.manual_only || !state.anchor_verified || state.running;
    $('quickAuto').value = state.auto;
    $('quickAuto').disabled = $('auto').disabled;
    $('quickAutoNote').textContent = state.running ? '停止引导后可更改。' : state.scope === 'demo' ?
      '合成演示仅支持手动 F9。' : $('auto').disabled ? '未验证的路线仅支持手动 F9。' : '可用 Alt+Z 撤销刚刚的标记。';
    for (const [id, quick, value] of [
      ['allow_capture','quickCapture', state.allow_capture === true],
      ['show_part_chain','quickChain', state.show_part_chain !== false]
    ]) {
      $(id).checked = $(quick).checked = value;
      $(id).disabled = $(quick).disabled = state.running;
    }
    $('autoNote').textContent = state.manual_only ?
      (state.scope === 'demo' ? '演示进度单独保存。' : '当前路线仅支持手动标记。') + '按 F9 标记当前点。' :
      (state.anchor_verified ? '首次默认关闭，所选档位仅对此已验证路线集保留。' : '') +
      '基础识别宝箱、调查和神瞳；全部还包括其他五类。可能误标，4 秒内按 Alt+Z 撤销。';
    $('show_other_parts_markers').checked = state.show_other_parts_markers !== false;
    $('show_other_parts_markers').disabled = state.running;
    $('navigation_mode').value = state.navigation_mode || 'up_graph';
    $('navigation_mode').disabled = state.running;
    $('marker_filter').value = state.marker_filter || 'all';
    $('marker_filter').disabled = state.running;
    $('hide_completed').checked = state.hide_completed === true;
    $('hide_completed').disabled = state.running;
    $('show_official_pins').checked = state.show_official_pins !== false;
    $('show_official_pins').disabled = state.running;
    $('sound_cue').checked = state.sound_cue !== false;
    $('sound_cue').disabled = state.running;
    $('overlay_opacity').value = String(state.overlay_opacity ?? 95);
    $('hud_scale').value = String(state.hud_scale ?? 100);
    $('opacity_value').textContent = $('overlay_opacity').value + '%';
    $('scale_value').textContent = $('hud_scale').value + '%';
    $('auto_hide_menus').checked = state.auto_hide_menus !== false;
    for (const id of ['overlay_opacity','hud_scale','auto_hide_menus','displayDefaults']) $(id).disabled = state.running;
    $('elevation').hidden = state.scope === 'demo' || !state.can_request_elevation;
    $('startElevated').disabled = state.running || !selected()?.available;
    $('preview').checked = state.preview;
    $('preview').disabled = state.running;
    document.body.dataset.theme = state.theme;
    for (const b of all('[data-theme-pick]'))
      b.setAttribute('aria-pressed',String(b.dataset.themePick === state.theme));
  }
  function drawOfficial(data) {
    const pins = data.scope !== 'demo' && data.official_progress;
    $('collection').hidden = !pins || !pins.total;
    $('resetOfficial').disabled = data.running || !data.can_reset_official;
    const cards = $('categoryCards');
    cards.replaceChildren();
    if ($('collection').hidden) return;
    $('officialProgress').textContent = '已收集 ' + pins.completed + ' / ' + pins.total;
    const groups = pins.categories || {};
    // Never substitute per-P route counts or guesses for verified sidecar statistics.
    for (const kind of [...officialOrder.filter(k=>Object.hasOwn(groups,k)),
      ...Object.keys(groups).filter(k=>!officialOrder.includes(k)).sort()]) {
      const {completed,total,remaining} = groups[kind];
      const name = Object.hasOwn(names,kind) ? names[kind] : kind;
      const tile = el('article','category');
      const heading = el('h3'); heading.append(icon(kind), name);
      const count = el('p','category-count');
      count.append(el('strong','',String(completed)), ' / ' + total);
      const bar = el('progress','');
      bar.max = total || 1; bar.value = completed;
      bar.setAttribute('aria-label',name + '：已收集 ' + completed + '，共 ' + total + '，剩余 ' + remaining);
      tile.append(heading, count, bar, el('small','', '还剩 ' + remaining + ' 个'));
      cards.append(tile);
    }
  }
  let lastState = 0;
  function render(data) {
    const previous = state;
    const changed = !state || data.revision !== state.revision;
    state = data;
    if (changed) {
      clearTimeout(noticeTimer);
      $('toast').hidden = true;
    }
    if (changed || (state.checking === undefined && !lastState)) {
      $('keyword').value = ''; filter = 'all'; grouped = false;
      chosen = (pendingPart() || data.parts.find(p=>p.available && p.number === data.current) ||
        data.parts.find(p=>p.available) || data.parts[0]).number;
    }
    if (!state.checking) lastState = Date.now();
    const demo = state.scope === 'demo';
    document.body.dataset.scope = data.scope;
    const official = data.bvid === 'BV1BMgj6MEz4';
    const active = data.parts.filter(p=>p.available);
    const total = active.reduce((sum,p)=>sum+p.total,0);
    const complete = active.reduce((sum,p)=>sum+p.completed,0);
    document.body.dataset.running = String(data.running);
    $('edition').textContent = demo ? '演示' : official ? '至冬 7.0' : '本地';
    $('author').textContent = demo ? '独立进度　/　不进入游戏' :
      official ? '你的影月月　/　主线 P02 至 P29' : '本地系列　/　' + data.bvid;
    $('title').replaceChildren(demo ? '合成' : official ? '至冬' : '本地',
      el('span','',demo ? '演示' : official ? '收集手册' : '路线'));
    drawOfficial(data);
    const next = pendingPart();
    $('next').hidden = !next || data.running;
    $('next').textContent = next ? '继续探索 ' + pp(next.number) + ' →' : '';
    $('next').title = next ? '只选中' + next.label + '，不会启动游戏或更改进度' : '';
    $('summary').textContent = total ? (data.candidate ? '候选已标 ' : '已收集 ') +
      complete + ' / ' + total + ' 个' : '全局进度待载入';
    $('globalCount').textContent = '已载入 ' + active.length + ' / ' + data.parts.length + ' P';
    $('globalBar').max = total || 1; $('globalBar').value = complete;
    $('globalBar').classList.toggle('unknown',!total);
    $('globalBar').setAttribute('aria-label', $('summary').textContent);
    // The 41px beetle has a 20px left offset. Never clip its antennae at either end.
    $('beetle').style.left = 'clamp(20px, ' + (total ? complete / total * 100 : 0) +
      '%, calc(100% - 21px))';
    $('beetle').classList.toggle('absent', !total);
    const allDone = total > 0 && total === complete && active.length === data.parts.length;
    const mood = allDone ? 'celebrate' : active.length && !data.checking ? 'happy' : 'sleepy';
    $('ushiMood').src = '/ushi_' + mood + '.png';
    $('ushiLine').textContent = allDone ? '哞！清单全打勾啦！' : mood === 'sleepy' ?
      '阿丑歇会儿，等路线准备好再出发。' : '本大爷和阿丑带路，至冬宝箱一个都跑不掉！';
    $('explain').textContent = demo ? '自制示例，不计入正式进度。' : !active.length ?
      '当前仅有标题。导入实录路线和地图后即可开始。' :
      data.primary_elevated ? '可用管理员权限启动引导，也可选择普通启动。' +
        (data.manual_only ? '这份路线仅支持 F9 手动标记。' : '默认手动 F9，自动标记需另行开启。') :
      data.candidate ? '这份路线仅支持 F9 手动标记。' :
      '选好分 P 点「启动跑图引导」，再切回《原神》即可开始导航～';
    $('note').textContent = demo ? '三个合成分 P 仅用于试用，不计入正式进度。' :
      official ? '主线为 P02 至 P29。跳过的点位仍会保留在未完成清单里。' :
      '点击“查看清单”可逐个核对点位。';
    if (data.checking) {
      $('summary').textContent = '正在核对本地路线…';
      $('explain').textContent = '大地图可能需要一些时间。校验完成后可启动。';
    }
    $('diagnosticWarning').textContent = demo ? '' : data.diagnostic_warning || '';
    $('diagnosticWarning').hidden = !$('diagnosticWarning').textContent;
    $('warning').hidden = !data.warning;
    $('warning').textContent = data.warning;
    $('demo').textContent = demo ? '返回正式目录' : '合成演示';
    $('previewNow').disabled = demo || data.running;
    for (const b of all('[data-tool]')) b.disabled = demo || data.running;
    $('import').disabled = $('demo').disabled = data.running;
    syncSettings(); draw();
    // Only celebrate transitions, never a completed row restored at first load.
    const finished = !changed && !data.running && active.find(p=>result(p) &&
      previous.parts.some(before=>before.number === p.number && before.available && before.remaining > 0));
    if (finished) {
      const suggestion = active.find(p=>p.number > finished.number && p.remaining > 0) || next;
      toast(pp(finished.number) + ' 清单完成！' + (allDone ? '全部收齐啦！' : ''), suggestion);
    } else if (data.notice) toast(data.notice);
    return Boolean(finished);
  }
  let listObserver, listAbort, openTicket, listFilter = 'all', returnPart;
  const objectURLs = new Set();
  function releaseImages() {
    if ($('lightbox').open) $('lightbox').close();
    openTicket = null;
    if (listObserver) listObserver.disconnect();
    if (listAbort) listAbort.abort();
    for (const url of objectURLs) URL.revokeObjectURL(url);
    objectURLs.clear();
  }
  function openInfo(p, caption) {
    releaseImages();
    returnPart = p.number;
    $('listEmpty').hidden = $('listFilters').hidden = true;
    $('infoTitle').textContent = pp(p.number) + ' · ' + p.label;
    $('infoCaption').textContent = caption;
    $('items').replaceChildren();
    $('choices').hidden = $('listFoot').hidden = $('listNote').hidden = true;
    confirmation = null;
    $('info').classList.remove('listing');
  }
  function videoTime(t) {
    const sec = Math.floor(t), h = Math.floor(sec / 3600);
    const two = n=>String(n).padStart(2,'0');
    return (h ? h + ':' : '') + two(Math.floor(sec/60)%60) + ':' + two(sec%60);
  }
  async function loadImage(holder, signal, ticket, part) {
    try {
      const res = await fetch('/api/thumb', {method:'POST', credentials:'omit', cache:'no-store', signal,
        headers:{'Content-Type':'application/json','X-TG-Session':session},
        body:JSON.stringify({revision:state.revision,part,id:holder.dataset.id,ticket})});
      if (!res.ok || res.headers.get('Content-Type') !== 'image/webp') throw Error();
      const blob = await res.blob();
      if (signal.aborted || openTicket !== ticket || !holder.isConnected) return;
      const url = URL.createObjectURL(blob);
      objectURLs.add(url);
      const image = el('img');
      image.alt = '点位画面'; image.decoding = 'async';
      image.src = url;
      image.onerror = () => {holder.textContent = '截图不可用'; holder.disabled = true;};
      holder.replaceChildren(image);
      holder.disabled = false;
    } catch (_) {
      if (!signal.aborted) holder.textContent = '截图不可用';
    }
  }
  function observeImages(ticket, number) {
    listAbort = new AbortController();
    const signal = listAbort.signal;
    listObserver = new IntersectionObserver((entries, obs)=>{
      for (const entry of entries) {
        const holder = entry.target;
        if (!entry.isIntersecting || signal.aborted) continue;
        obs.unobserve(holder);
        loadImage(holder, signal, ticket, number);
      }
    }, {root:$('items')});
    for (const thumb of all('#items .thumb')) listObserver.observe(thumb);
  }
  // One button per covered segment. A checklist ticket authorizes an
  // existing point, never an archive member name, a local path or a URL.
  function makeTeleport(p, item, ticket) {
    const b = el('button','teleport');
    b.type = 'button';
    b.dataset.segment = String(item.segment);
    b.setAttribute('aria-haspopup','dialog');
    b.setAttribute('aria-controls','lightbox');
    const title = '需传送至：' + item.teleport.label;
    const teleportHeading = el('span','tp-title'); teleportHeading.append(icon('teleport'),title);
    b.append(teleportHeading,el('span','tp-open','（点我看大地图传送位置）'));
    let cached;
    b.onclick = async()=>{
      if (busy || b.disabled || !listAbort || ticket !== openTicket) return;
      const {signal} = listAbort;
      b.disabled = true;
      b.setAttribute('aria-busy','true');
      const stale = ()=>signal.aborted || ticket !== openTicket || !b.isConnected || !$('info').open;
      try {
        if (!cached) {
          const res = await fetch('/api/teleport',{method:'POST', credentials:'omit', cache:'no-store', signal,
            headers:{'Content-Type':'application/json','X-TG-Session':session},
            body:JSON.stringify({revision:state.revision,part:p.number,id:item.id,ticket})});
          if (!res.ok || res.headers.get('Content-Type') !== 'image/webp') throw Error();
          const data = await res.blob();
          if (stale()) return;
          const url = URL.createObjectURL(data);
          objectURLs.add(url);
          const check = new Image();
          check.src = url;
          await check.decode();
          if (check.naturalWidth !== 480 || check.naturalHeight !== 270) throw Error();
          cached = url;
        }
        if (stale() || b.hidden || !objectURLs.has(cached) || $('lightbox').open) return;
        $('photoTitle').textContent = pp(p.number) + ' · ' + title;
        $('photoNote').textContent = '图片仅供参考，请在游戏内自行传送。按 Esc 返回清单。';
        $('photo').src = cached;
        $('photo').alt = item.teleport.label + ' 大地图传送位置';
        b.disabled = false;
        b.focus({preventScroll:true});
        $('lightbox').showModal();
      } catch (_) {
        if (!stale()) toast('此段传送图暂不可用，请刷新清单后重试。');
      } finally {
        b.disabled = false;
        b.removeAttribute('aria-busy');
      }
    };
    return b;
  }
  function applyListFilter() {
    let visible = 0;
    const banners = new Map();
    for (const b of all('#items .teleport')) {
      b.hidden = true;
      banners.set(b.dataset.segment,b);
    }
    for (const row of all('#items .item')) {
      const show = listFilter === 'all' || (listFilter === 'pending' ?
        !row.classList.contains('completed') : row.classList.contains(listFilter));
      row.hidden = !show;
      if (!show) continue;
      ++visible;
      const banner = banners.get(row.dataset.segment);
      if (banner) {
        if (row.previousElementSibling !== banner) row.before(banner);
        banner.hidden = false;
        banners.delete(row.dataset.segment);
      }
    }
    for (const b of all('[data-state]')) b.setAttribute('aria-pressed', String(b.dataset.state === listFilter));
    $('listEmpty').hidden = visible > 0;
    $('listEmpty').textContent = visible ? '' : {all:'本集还没有点位。', pending:'本集没有待收集的点位。',
      skipped:'本集没有跳过的点位。', completed:'还没有标为完成的点位。'}[listFilter];
  }
  for (const b of all('[data-state]')) b.onclick = () => {
    listFilter = b.dataset.state;
    $('items').scrollTop = 0;
    applyListFilter();
  };
  function drawList(p, listing, scroll=0, focus='') {
    const {items,ticket} = listing;
    const remaining = items.filter(i=>i.state !== 'completed').length;
    openInfo(p, '还剩 ' + remaining + ' / ' + items.length + ' 个 · 跳过不算完成');
    $('info').classList.add('listing');
    $('listFoot').hidden = $('listFilters').hidden = false;
    // Compare only categories explicitly counted in the title. Unnumbered
    // categories are unknown, not zero; the point list is the source of truth.
    const counts = new Map();
    for (const i of items) counts.set(i.kind, 1 + (counts.get(i.kind) || 0));
    const gaps = Object.entries(p.counts).filter(([k,v]) => Object.hasOwn(names,k) && (counts.get(k) || 0) !== v)
      .map(([k,v]) => (names[k] || k) + ' ' + (counts.get(k) || 0) + '/' + v);
    if (gaps.length && state.scope !== 'demo') {
      $('listNote').hidden = false;
      $('listNote').textContent = '清单 / 视频标题：' + gaps.join('、') + '。';
      $('listNote').append(el('span','source-counts','清单含地表可定位的点。洞窟或室内请对照攻略，已列出的点可按 F9 标记。'));
    }
    openTicket = ticket;
    $('resetPart').disabled = state.running || !p.markable || !items.some(i=>i.state !== 'pending');
    $('resetPart').onclick = () => run(()=>askMark(p,true));
    const frag = document.createDocumentFragment();
    let focusButton;
    const shownSegments = new Set();
    for (const item of items) {
      if (item.teleport && !shownSegments.has(item.segment)) {
        shownSegments.add(item.segment);
        frag.append(makeTeleport(p,item,ticket));
      }
      const entry = el('div','item ' + item.state);
      if (item.teleport) entry.dataset.segment = String(item.segment);
      entry.setAttribute('role','listitem');
      const imageSlot = el(item.has_thumbnail ? 'button' : 'span',
        item.has_thumbnail ? 'thumb' : 'no-thumb', item.has_thumbnail ? '载入中' : '无截图');
      const stamp = videoTime(item.time);
      if (item.has_thumbnail) {
        imageSlot.disabled = true;
        imageSlot.dataset.id = item.id;
        imageSlot.setAttribute('aria-label', '查看第 ' + item.ordinal + ' 个点位的截图 · ' + stamp);
        imageSlot.setAttribute('aria-haspopup','dialog');
        imageSlot.setAttribute('aria-controls','lightbox');
        imageSlot.onclick = () => {
          const image = imageSlot.querySelector('img');
          if (!image || !image.naturalWidth || !objectURLs.has(image.src) || openTicket !== ticket) return;
          // Reuse the authenticated object URL. No second request and no fabricated enlargement.
          $('photoTitle').textContent = pp(p.number) + ' · ' + title.textContent + ' · ' + stamp;
          $('photoNote').textContent = '按 Esc 或点空白处返回清单';
          $('photo').src = image.src;
          $('photo').alt = $('photoTitle').textContent + ' 截图';
          $('lightbox').showModal();
        };
      }
      const t = el('div','item-meta');
      const kind = names[item.kind] || item.kind;
      const title = el('strong','',String(item.ordinal).padStart(2,'0') + ' · ' + kind +
        (item.sequence ? ' #' + item.sequence : item.label ? ' · ' + item.label : ''));
      const clock = el('span','stamp'); clock.append(icon('time'),stamp);
      const hint = item.hint.replace(/（影月月 [0-9:]+）$/u,'');
      const subtitle = el('p','');
      subtitle.append(clock);
      if (hint && hint !== kind) subtitle.append(el('span','hint',hint));
      if (item.state === 'skipped') subtitle.append(el('span','skipped','已跳过'));
      t.append(title,subtitle);
      const done = item.state === 'completed';
      const toggle = el('button','toggle', done ? '✓ 已完成' : '标为完成');
      toggle.setAttribute('aria-pressed',String(done));
      toggle.title = (done ? '撤销完成' : '标为完成') + ' · ' + stamp;
      toggle.setAttribute('aria-label',toggle.title + ' ' + kind + ' ' + item.ordinal);
      toggle.disabled = state.running || !p.markable;
      toggle.onclick = () => run(async()=>{
        if (state.running || openTicket !== ticket) return;
        listObserver.disconnect();
        listAbort.abort();
        toggle.disabled = true;
        toggle.textContent = '保存中…';
        try {
          const result = await call('item',{part:p.number,id:item.id,ticket,done:!done});
          render(result.state);
          if ($('info').open && openTicket === ticket)
            drawList(state.parts.find(row=>row.number === p.number),result.list,$('items').scrollTop,item.id);
        } catch (e) {
          $('info').close();
          throw e;
        }
      });
      if (item.id === focus) focusButton = toggle;
      entry.append(imageSlot,t,toggle);
      frag.append(entry);
    }
    $('items').append(frag);
    applyListFilter();
    if (!$('info').open) $('info').showModal();
    $('items').scrollTop = scroll;
    if (focusButton) {
      const row = focusButton.closest('.item');
      if (row.hidden) {
        const shown = all('#items .item:not([hidden])');
        const nearest = shown.find(e=>row.compareDocumentPosition(e) & Node.DOCUMENT_POSITION_FOLLOWING) ||
          shown[shown.length-1];
        focusButton = nearest?.querySelector('.toggle') || $('listFilters').querySelector('[aria-pressed=true]');
      }
      focusButton.focus({preventScroll:true});
      focusButton.scrollIntoView({block:'nearest'});
    }
    observeImages(ticket,p.number);
  }
  async function showInfo(p) {
    choose(p.number);
    if (p.available) {
      listFilter = 'all';
      drawList(p,await call('list',{part:p.number}));
      return;
    }
    openInfo(p,p.title);
    $('items').append(el('p','', '标题不含真实点位，不能据此导航或写入完成记录。'));
    $('info').showModal();
  }
  async function askMark(p,reset=false) {
    choose(p.number);
    const permit = await call(reset ? 'prepare-reset' : 'prepare',{part:p.number});
    if (reset && !$('info').open) return;
    openInfo(p, (reset ? '将本 P 的 ' + permit.count + ' 条完成或跳过记录恢复为未完成。其他 P 不变。' :
      '将本 P 剩余 ' + permit.remaining + ' 个点位（含已跳过）全部记为已完成。') +
      '只修改' + (state.scope === 'demo' ? '合成演示' : '本机清单') + '进度，不操作游戏。');
    confirmation = {part:p.number,confirm:permit.confirm,reset};
    $('choices').hidden = false;
    $('confirm').textContent = reset ? '确认重置 ' + pp(p.number) : '确认整 P 完成';
    if (!$('info').open) $('info').showModal();
    $('choices').querySelector('[data-close]').focus();
  }
  $('confirm').onclick = () => run(async () => {
    if (!confirmation) return;
    const {reset,...c} = confirmation;
    confirmation = null;
    $('info').close();
    render(await call(reset ? 'reset' : 'mark',c));
    if (reset) toast(pp(c.part) + ' 已重置。');
    focusAfterList();
  });
  function focusAfterList() {
    if (document.querySelector('dialog[open]') || document.activeElement !== document.body) return;
    const btn = document.querySelector('.card[data-part="' + returnPart + '"] .text') ||
      document.querySelector('.card.active .choose') || $('keyword');
    btn?.focus({preventScroll:true});
  }
  $('lightbox').addEventListener('close',()=>{ $('photo').removeAttribute('src'); });
  $('info').addEventListener('close',()=>{
    if ($('info').open) return;
    focusAfterList();
    releaseImages();
    $('items').replaceChildren();
    confirmation = null;
  });
  $('shortcuts').onclick = () => {
    $('toast').hidden = true;
    $('hotkeys').showModal();
  };
  document.addEventListener('keydown', e=>{
    if (e.key !== '?' || e.repeat || e.altKey || e.ctrlKey || e.metaKey || e.isComposing ||
        e.target.closest('input,textarea,select,[contenteditable]') || document.querySelector('dialog[open]')) return;
    e.preventDefault();
    $('shortcuts').click();
  });
  $('more').onclick = () => {
    if (!state) return;
    $('toast').hidden = true;
    $('maintenance').open = false;
    $('drawer').showModal();
  };
  for (const b of all('[data-close]')) b.onclick = () => b.closest('dialog').close();
  for (const d of all('dialog')) {
    d.addEventListener('close',()=>{ if (d.contains($('toast'))) document.body.append($('toast')); });
    d.addEventListener('click',e=>{
      if (e.target !== d) return;
      const r=d.getBoundingClientRect();
      if (e.clientX<r.left || e.clientX>r.right || e.clientY<r.top || e.clientY>r.bottom) d.close();
    });
  }
  for (const b of all('[data-filter]')) b.onclick = () => { filter = b.dataset.filter; draw(); };
  $('keyword').oninput = draw;
  $('reset').onclick = () => { $('keyword').value = ''; filter = 'all'; draw(); };
  $('group').onclick = () => { grouped = !grouped; draw(); };
  $('refresh').onclick = () => run(async()=>{ const finished = render(await call('state')); if (!finished && !state.warning) toast('已刷新本机进度。'); });
  $('previewNow').onclick = () => run(async()=>{ render(await call('preview')); $('drawer').close(); });
  $('start').onclick = () => run(async()=>{
    const part = chosen;
    $('start').disabled = true;
    $('start').textContent = '正在启动…';
    try { render(await call('start',{part})); }
    finally { choose(state.running ? part : chosen); }
  });
  $('stop').onclick = () => run(async()=>{
    $('stop').disabled = true;
    $('stop').textContent = '正在停止…';
    try { render(await call('stop',{run_id:state.run_id})); }
    catch (e) { render(await call('state')); throw e; }
  });
  $('demo').onclick = () => run(async()=>{
    render(await call('switch',{scope:state.scope==='demo'?'real':'demo'}));
    $('drawer').close(); window.scrollTo(0,0);
  });
  $('connect').onclick = $('import').onclick = () => run(async()=>{
    const before = state.revision;
    const next = await call('import');
    render(next);
    if (before !== next.revision) { $('drawer').close(); window.scrollTo(0,0); toast('本地系列已载入。'); }
  });
  for (const b of all('[data-tool]')) b.onclick = () => run(async()=>{
    await call('tool',{tool:b.dataset.tool,part:chosen}); $('drawer').close();
  });
  for (const b of all('[data-theme-pick]')) b.onclick = () => run(async()=>{
    if (state && b.dataset.themePick !== state.theme)
      render(await call('settings',{theme:b.dataset.themePick,auto:state.auto,preview:state.preview}));
  });
  $('show_other_parts_markers').onchange = () => run(async()=>{
    const choice = $('show_other_parts_markers');
    choice.disabled = true;
    render(await call('markers',{show_other_parts_markers:choice.checked}));
  });
  $('navigation_mode').onchange = () => run(async()=>{
    const choice = $('navigation_mode');
    choice.disabled = true;
    try { render(await call('navigation-mode',{navigation_mode:choice.value})); }
    finally { choice.value = state.navigation_mode || 'up_graph'; choice.disabled = state.running; }
  });
  $('marker_filter').onchange = () => run(async()=>{
    const choice = $('marker_filter');
    choice.disabled = true;
    render(await call('marker-filter',{marker_filter:choice.value}));
  });
  $('hide_completed').onchange = () => run(async()=>{
    const choice = $('hide_completed');
    const wanted = choice.checked;
    choice.disabled = true;
    try { render(await call('hide-completed',{hide_completed:wanted})); }
    finally { choice.checked = state.hide_completed === true; choice.disabled = state.running; }
  });
  $('show_official_pins').onchange = () => run(async()=>{
    const choice = $('show_official_pins');
    choice.disabled = true;
    render(await call('official-pins',{show_official_pins:choice.checked}));
  });
  $('resetOfficial').onclick = () => run(async()=>{
    if (!state.can_reset_official || state.running) return;
    const permit = await call('prepare-official-reset');
    officialTicket = {confirm:permit.confirm, revision:state.revision};
    $('officialConfirmCount').textContent = '将恢复 ' + permit.count + ' 个官方点位为未收集。';
    $('officialConfirm').showModal();
  });
  $('officialConfirm').addEventListener('close',()=>{ officialTicket = null; });
  $('officialSubmit').onclick = () => run(async()=>{
    const saved = officialTicket; officialTicket = null;
    $('officialConfirm').close();
    if (!saved || saved.revision !== state.revision) throw Error('系列已变化，请重新确认。');
    render(await call('reset_official',{confirm:saved.confirm}));
    toast('官方勾选已清空，视频路线进度未改变。');
  });
  for (const [slider,label] of [['overlay_opacity','opacity_value'],['hud_scale','scale_value']])
    $(slider).oninput = () => { $(label).textContent = $(slider).value + '%'; };
  function saveDisplay(defaults, extras={}) {
    if (!state || state.running) return;
    if (busy) { syncSettings(); return; }
    return run(async()=>{
      const values = defaults ? {overlay_opacity:95,hud_scale:100,auto_hide_menus:true} :
        {overlay_opacity:Number($('overlay_opacity').value),hud_scale:Number($('hud_scale').value),auto_hide_menus:$('auto_hide_menus').checked};
      Object.assign(values, extras);
      if (defaults && state.allow_capture === true) values.allow_capture = false;
      if (defaults && state.show_part_chain === false) values.show_part_chain = true;
      for (const id of ['overlay_opacity','hud_scale','auto_hide_menus','displayDefaults',
        'allow_capture','show_part_chain','quickCapture','quickChain']) $(id).disabled = true;
      render(await call('display-prefs', values));
    });
  }
  for (const id of ['overlay_opacity','hud_scale','auto_hide_menus']) $(id).onchange = () => saveDisplay(false);
  // One save path for both surfaces. Re-render from confirmed state on error or a busy app.
  for (const [id, quick] of [['allow_capture','quickCapture'],['show_part_chain','quickChain']]) {
    for (const from of [id,quick]) $(from).onchange = () => {
      if (!state || state.running || busy) { if (state) syncSettings(); return; }
      $(id).checked = $(quick).checked = $(from).checked;
      return saveDisplay(false,{[id]:$(id).checked});
    };
  }
  $('displayDefaults').onclick = () => saveDisplay(true);
  $('sound_cue').onchange = () => run(async()=>{
    const choice = $('sound_cue');
    choice.disabled = true;
    render(await call('sound-cue',{sound_cue:choice.checked}));
  });
  $('adminLaunch').onclick = $('startElevated').onclick = () => run(async()=>{
    if (state.scope !== 'real' || !state.can_request_elevation || !selected()?.available || state.running || !chosen) return;
    $('drawer').close();
    render(await call('start-elevated',{part:chosen}));
  });
  for (const id of ['theme','preview']) $(id).onchange = () => run(async()=>{
    render(await call('settings',{theme:$('theme').value,auto:state.scope === 'demo' ? state.auto : $('auto').value,preview:$('preview').checked}));
  });
  for (const from of ['auto','quickAuto']) $(from).onchange = () => {
    if (!state || state.scope === 'demo' || state.manual_only || !state.anchor_verified || state.running || busy) {
      if (state) syncSettings(); return;
    }
    const value = $(from).value;
    $('auto').value = $('quickAuto').value = value;
    $('auto').disabled = $('quickAuto').disabled = true;
    return run(async()=>render(await call('settings',{theme:state.theme,auto:value,preview:state.preview})));
  };
  async function heartbeat(focus=false) {
    if (busy || !state) return;
    try {
      const ping = await call('ping');
      if (!busy && (ping.changed || ping.running !== state.running ||
          (focus && !ping.running && Date.now() - lastState > 20000 && state.parts.some(p=>p.available))))
        await run(async()=>render(await call('state')));
    } catch (_) { /* A transient busy file chooser is not a server failure. */ }
  }
  let lastBeat = 0;
  setInterval(()=>{
    if (state?.running || Date.now() - lastBeat >= 12000) {
      lastBeat = Date.now();
      heartbeat();
    }
  },1200);
  window.addEventListener('focus',()=>heartbeat(true));
  window.addEventListener('pagehide',()=>{ if (state) call('bye',{},true).catch(()=>{}); });
  run(async()=>{
    const data = await call('catalog'); render(data);
    if (data.checking) render(await call('state'));
  });
})();

