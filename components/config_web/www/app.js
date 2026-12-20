'use strict';
/* ==========================================================================
   USB 网关 · ESP32-S3 —— 控制台 app.js
   Vanilla ES6+，零依赖。后端契约：
     GET  /api/nodes            status_data（?audit=1 附 nvs）
     GET  /api/status           status_data 同构别名
     GET  /api/egress/probe     实时探测 host 路（{ok,usb,ms}）
     POST /save                 {rules} | {sub_url[,keep_url]} | {ssid,password}
     POST /api/test             {all:true} | {name}
     POST /api/select           {name}
     POST /api/egress           {name:'host'|'wifi'}
     POST /api/gproxy           {gproxy:bool}
     POST /api/ap               {on:bool}
     POST /api/geoip            {geoip_url}
     POST /api/sta              {name}
     POST /api/sta_disc         {}
     POST /api/wifi_del         {name}
   ========================================================================== */

const $ = (id) => document.getElementById(id);
const SVGNS = 'http://www.w3.org/2000/svg';

/* ---------------------------------------------------------------- 小工具 */
function el(tag, text, cls) {
  const e = document.createElement(tag);
  if (text != null) e.textContent = text;
  if (cls) e.className = cls;
  return e;
}
function icon(id, cls) {
  const s = document.createElementNS(SVGNS, 'svg');
  if (cls) s.setAttribute('class', cls);
  const u = document.createElementNS(SVGNS, 'use');
  u.setAttribute('href', '#' + id);
  s.appendChild(u);
  return s;
}
function clear(node) { while (node.firstChild) node.removeChild(node.firstChild); }
function fill(node, ...kids) { clear(node); for (const k of kids) node.appendChild(k); }

function fmtUptime(s) {
  s = Math.max(0, Math.floor(s || 0));
  const h = Math.floor(s / 3600), m = Math.floor((s % 3600) / 60), sec = s % 60;
  if (h) return h + 'h ' + m + 'm';
  if (m) return m + 'm ' + sec + 's';
  return sec + 's';
}
const latLabel = (ms) => (ms > 0 ? ms + ' ms' : ms === -1 ? '超时' : ms === -2 ? '失败' : '未测');
const latClass = (ms) => (ms > 0 ? (ms < 150 ? 'good' : ms <= 400 ? 'warn' : 'bad') : ms < 0 ? 'bad' : 'dim');
const egressUp = (d) => (d.egress === 'wifi' ? d.sta : d.usb);

/* 与后端 routing_parse 对齐：去注释（尊重引号）、去 `- ` 前缀、MATCH 不计入 */
function stripComment(s) {
  let quote = 0;
  for (let i = 0; i < s.length; i++) {
    const c = s[i];
    if (quote) {
      if (c === '\\' && quote === '"') { i++; continue; }
      if (c === quote) quote = 0;
    } else if (c === '"' || c === "'") quote = c;
    else if (c === '#' && (i === 0 || /\s/.test(s[i - 1]))) return s.slice(0, i);
  }
  return s;
}
function ruleLines(text) {
  const out = [];
  for (const raw of String(text || '').split('\n')) {
    let line = stripComment(raw).trim();
    if (!line) continue;
    if (/^-\s/.test(line)) line = line.replace(/^-\s+/, '').trim();
    if (!line) continue;
    out.push(line);
  }
  return out;
}
function countRules(text) {
  let n = 0;
  for (const line of ruleLines(text)) {
    const type = (line.split(',')[0] || '').trim().toUpperCase();
    if (type === 'MATCH') continue;
    n++;
  }
  return n;
}

/* ---------------------------------------------------------------- 常量 */
const pageSize = 12;
const proxyAddress = '192.168.88.1:1080';
const paths = { host: '主机网络', wifi: '自身 Wi-Fi' };
const NAT_RECIPE_CMD = 'New-NetNat -Name EspNat -InternalIPInterfaceAddressPrefix 192.168.88.0/24';
const EGRESS_I18N = {
  zh: {
    title: '切换到主机网络（host）',
    desc: '切换后新连接将优先经 USB 主机网络出站；若 host 路不通，上游会自动兜底走自身 Wi-Fi。',
    probeLabel: 'host 路：',
    probing: '探测中…',
    probeOk: (ms) => '通' + (ms > 0 ? '（' + ms + ' ms）' : ''),
    probeFail: (usb) => (usb === false ? '不通（USB 未连接）' : '不通'),
    reprobe: '重新探测',
    recipeTitle: 'Windows NAT 配方（管理员 PowerShell）：',
    recipeCopy: '复制 NAT 命令',
    recipePrereq: '前置：需先启用 Windows 可选功能 Containers / VirtualMachinePlatform / Microsoft-Hyper-V-All（任一提供 WinNAT）。',
    cancel: '取消',
    confirm: '确认切换',
    switching: '正在切换至主机网络…',
    verifying1: '已切至 host，正在验证 host 路（第 1/2 次）…',
    verifying2: '第 1 次不通，正在重试验证（第 2/2 次）…',
    verifyOk: (ms) => 'host 路验证通过' + (ms > 0 ? '（' + ms + ' ms）' : ''),
    verifyFail: 'host 路不通，档位保持 host，上游暂走 Wi-Fi',
    toastHostOk: '已切换为主机网络，host 路连通。',
    toastHostFail: 'host 路不通，上游暂走 Wi-Fi',
    toastWifiOk: '代理出口已切换为自身 Wi-Fi。',
    rowLabel: 'host 路探测',
    bootPending: '上电探测中…',
    bootRetrying: '首探不通，等待 30s 重试…',
    bootOk: (ms) => '通' + (ms > 0 ? '（' + ms + ' ms）' : ''),
    bootFailHost: '不通（上游暂走 Wi-Fi）',
    bootFailWifi: '不通（已切至自身 Wi-Fi）',
  },
  en: {
    title: 'Switch to Host Network (host)',
    desc: 'New connections will try the USB host uplink first; if unreachable, traffic falls back to onboard Wi-Fi.',
    probeLabel: 'Host path: ',
    probing: 'Probing…',
    probeOk: (ms) => 'Reachable' + (ms > 0 ? ' (' + ms + ' ms)' : ''),
    probeFail: (usb) => (usb === false ? 'Unreachable (USB disconnected)' : 'Unreachable'),
    reprobe: 'Re-probe',
    recipeTitle: 'Windows NAT recipe (Admin PowerShell):',
    recipeCopy: 'Copy NAT command',
    recipePrereq: 'Prerequisite: enable Containers / VirtualMachinePlatform / Microsoft-Hyper-V-All (for WinNAT).',
    cancel: 'Cancel',
    confirm: 'Confirm',
    switching: 'Switching to host…',
    verifying1: 'Switched to host, verifying host path (1/2)…',
    verifying2: 'Attempt 1 failed, retrying verification (2/2)…',
    verifyOk: (ms) => 'Host path verified' + (ms > 0 ? ' (' + ms + ' ms)' : ''),
    verifyFail: 'Host path unreachable; staying on host with Wi-Fi fallback',
    toastHostOk: 'Switched to Host network; host path reachable.',
    toastHostFail: 'Host path unreachable; upstream falling back to Wi-Fi.',
    toastWifiOk: 'Switched egress to onboard Wi-Fi.',
    rowLabel: 'Host path probe',
    bootPending: 'Boot probe pending…',
    bootRetrying: 'Attempt 1 failed, retrying in 30s…',
    bootOk: (ms) => 'Reachable' + (ms > 0 ? ' (' + ms + ' ms)' : ''),
    bootFailHost: 'Unreachable (Wi-Fi fallback)',
    bootFailWifi: 'Unreachable (switched to Wi-Fi)',
  },
};
function egressLang() {
  try {
    const q = new URLSearchParams(location.search).get('lang');
    if (q && /^en/i.test(q)) return 'en';
    if (q && /^zh/i.test(q)) return 'zh';
  } catch (_) { /* ignore */ }
  return /^en/i.test(document.documentElement.lang || '') ? 'en' : 'zh';
}
const et = () => EGRESS_I18N[egressLang()] || EGRESS_I18N.zh;
const proxyHealth = { online: '已收到代理响应', ready: '就绪', off: '未就绪', failed: '上次连接失败' };
const auditKeys = {
  wifi: 'Wi-Fi 凭据', egress: '代理出口', gproxy: '全局代理', ap_manual: '配置热点(手动)',
  ap_key: '热点密码', sub_url: '订阅地址', geoip_url: 'GEOIP 地址', geoip_blob: 'GEOIP 缓存',
  node: '选中节点', nodes_v2: '节点列表', latency_v1: '测试缓存', rules: '规则', error: '错误记录',
};

/* ---------------------------------------------------------------- 状态 */
let view = 'overview';
let data = null;
let timer = null;
let busy = false;
let serial = 0;
let rulesDirty = false;
let geoipDirty = false;
let page = 0;
let typeFilter = '';
let viewMode = 'grid';
let offline = false;
let booted = false;
let subDrawerSync = null;
let subAction = '';
let lastHostVerify = null;
const overlays = [];

const wifiOp = (d) => (d && d.wifi) || { state: 'idle', ssid: '', error: '' };
const dlOp = (d) => (d && d.dl) || { kind: null, state: 'idle', error: '' };
const wifiBusy = (d) => wifiOp(d).state === 'connecting';
const dlBusy = (d, kind) => {
  const s = dlOp(d);
  return s.state === 'downloading' && (!kind || s.kind === kind);
};

function applyData(next) {
  const prev = data;
  data = next;
  if (!prev || !next) return;
  const pw = wifiOp(prev), nw = wifiOp(next);
  if (pw.state === 'connecting' && nw.state !== 'connecting') {
    if (nw.state === 'failed') toast(nw.error || 'Wi-Fi 连接失败', 'error');
    else if (next.sta) toast('Wi-Fi 已连接并保存' + (next.ssid ? '：' + next.ssid : '。'), 'success');
  }
  const pd = dlOp(prev), nd = dlOp(next);
  if (pd.state === 'downloading' && nd.state !== 'downloading') {
    if (nd.state === 'failed') toast(nd.error || (pd.kind === 'geoip' ? 'GEOIP 更新失败' : '订阅更新失败'), 'error');
    else toast(pd.kind === 'geoip' ? 'GEOIP 库已更新并保存。' : '订阅已更新。', 'success');
  }
}

/* ---------------------------------------------------------------- 主题 */
function toggleTheme() {
  const next = document.documentElement.dataset.theme === 'dark' ? 'light' : 'dark';
  document.documentElement.dataset.theme = next;
  try { localStorage.setItem('gw-theme', next); } catch (_) { /* 隐私模式 */ }
}

/* ---------------------------------------------------------------- Toast */
function toast(msg, kind = 'info') {
  const host = $('toasts');
  while (host.children.length >= 4) host.removeChild(host.firstChild);
  const t = el('div', null, 'toast ' + kind);
  t.setAttribute('role', kind === 'error' ? 'alert' : 'status');
  t.appendChild(icon(kind === 'success' ? 'i-check' : kind === 'warning' || kind === 'error' ? 'i-alert' : 'i-info'));
  t.appendChild(el('span', msg, 't-msg'));
  const x = el('button', null, 't-x');
  x.type = 'button';
  x.setAttribute('aria-label', '关闭提示');
  x.appendChild(icon('i-x'));
  t.appendChild(x);
  host.appendChild(t);
  let done = false;
  const close = () => {
    if (done) return;
    done = true;
    t.classList.add('out');
    t.addEventListener('animationend', () => t.remove(), { once: true });
    setTimeout(() => t.remove(), 500);
  };
  x.addEventListener('click', close);
  if (kind !== 'error') setTimeout(close, 3500);
}

/* ---------------------------------------------------------------- 覆盖层 */
const OVERLAY_Z_BASE = 70;

function syncOverlayZ() {
  for (let i = 0; i < overlays.length; i++) {
    overlays[i].scrim.style.zIndex = String(OVERLAY_Z_BASE + 2 * i);
    overlays[i].wrap.style.zIndex = String(OVERLAY_Z_BASE + 1 + 2 * i);
  }
}

function openOverlay(node, onClose, rootClass) {
  const scrim = el('div', null, 'scrim');
  const wrap = rootClass ? el('div', null, rootClass) : node;
  if (rootClass) wrap.appendChild(node);
  $('overlayRoot').appendChild(scrim);
  $('overlayRoot').appendChild(wrap);
  document.body.classList.add('overlay-open');
  const entry = { scrim, wrap, node, onClose, close: null };
  overlays.push(entry);
  syncOverlayZ();
  const close = () => {
    const i = overlays.indexOf(entry);
    if (i < 0) return;
    overlays.splice(i, 1);
    scrim.remove();
    wrap.remove();
    syncOverlayZ();
    if (!overlays.length) document.body.classList.remove('overlay-open');
    if (entry.onClose) entry.onClose();
  };
  entry.close = close;
  scrim.addEventListener('click', close);
  const f = node.querySelector('input:not([type=hidden]):not([disabled]),select,textarea,button:not([disabled])');
  if (f) setTimeout(() => f.focus(), 40);
  return close;
}

function confirmDialog(title, message, confirmLabel = '确定', danger = false) {
  return new Promise((resolve) => {
    let result = false;
    const m = el('div', null, 'modal');
    m.setAttribute('role', 'dialog');
    m.setAttribute('aria-modal', 'true');
    m.appendChild(el('div', title, 'm-head'));
    m.appendChild(el('div', message, 'm-body'));
    const foot = el('div', null, 'm-foot');
    const cancel = el('button', '取消', 'btn'); cancel.type = 'button';
    const ok = el('button', confirmLabel, 'btn ' + (danger ? 'danger' : 'primary')); ok.type = 'button';
    foot.appendChild(cancel); foot.appendChild(ok);
    m.appendChild(foot);
    const close = openOverlay(m, () => resolve(result), 'modal-root');
    cancel.addEventListener('click', close);
    ok.addEventListener('click', () => { result = true; close(); });
  });
}

function openDrawer(title, onClose) {
  const d = el('div', null, 'drawer');
  d.setAttribute('role', 'dialog');
  d.setAttribute('aria-modal', 'true');
  d.setAttribute('aria-label', title);
  const head = el('div', null, 'd-head');
  head.appendChild(el('h2', title, ''));
  const x = el('button', null, 'icon-btn');
  x.type = 'button';
  x.setAttribute('aria-label', '关闭');
  x.appendChild(icon('i-x'));
  head.appendChild(x);
  const body = el('div', null, 'd-body');
  d.appendChild(head); d.appendChild(body);
  const close = openOverlay(d, onClose, 'drawer-root');
  x.addEventListener('click', close);
  return { close, head, body, root: d };
}

/* ---------------------------------------------------------------- 剪贴板 */
async function copyText(text) {
  const ok = () => toast('已复制 ' + text, 'success');
  try {
    if (navigator.clipboard && navigator.clipboard.writeText) {
      await navigator.clipboard.writeText(text);
      ok();
      return;
    }
  } catch (_) { /* http 或权限受限 → 回退 */ }
  const ta = el('textarea');
  ta.value = text;
  ta.setAttribute('readonly', '');
  ta.style.cssText = 'position:fixed;top:0;left:0;opacity:0;pointer-events:none';
  document.body.appendChild(ta);
  ta.select();
  ta.setSelectionRange(0, text.length);
  let copied = false;
  try { copied = document.execCommand('copy'); } catch (_) { copied = false; }
  ta.remove();
  toast(copied ? '已复制 ' + text : '复制失败', copied ? 'success' : 'error');
}

/* ---------------------------------------------------------------- 网络 */
function schedule() {
  clearTimeout(timer);
  const fast = data && ((data.test && data.test.running) || wifiBusy(data) || dlBusy(data));
  const delay = fast ? 2000 : 3000;
  timer = setTimeout(read, delay);
}

async function read() {
  if (busy) return;
  const token = ++serial;
  const url = '/api/nodes' + (view === 'network' ? '?audit=1' : '');
  let result;
  try {
    const resp = await fetch(url, { cache: 'no-store' });
    if (!resp.ok) throw new Error('HTTP ' + resp.status);
    result = await resp.json();
  } catch (_) {
    if (token !== serial) return;
    offline = true;
    if (!booted) { booted = true; const b = $('boot'); if (b) b.hidden = true; }
    renderAll();
    schedule();
    return;
  }
  if (token !== serial) return;
  offline = false;
  applyData(result);
  if (!booted) { booted = true; const b = $('boot'); if (b) b.hidden = true; }
  renderAll();
  schedule();
}

/* 普通发送：乐观与否由调用方决定；成功后用响应刷新 data */
async function send(path, body, success) {
  if (busy) return false;
  busy = true;
  ++serial;
  clearTimeout(timer);
  renderAll();
  try {
    const resp = await fetch(path, {
      method: 'POST',
      headers: { 'Content-Type': 'application/json' },
      body: JSON.stringify(body),
    });
    const result = await resp.json().catch(() => ({}));
    if (!resp.ok) {
      if (result.nodes) applyData(result);
      toast(result.error || ('操作失败（HTTP ' + resp.status + '）'), 'error');
      return false;
    }
    if (result.nodes) applyData(result);
    if ('rules' in body) { rulesDirty = false; const rb = $('rulesBadge'); if (rb) rb.hidden = true; }
    if ('geoip_url' in body) geoipDirty = false;
    if (success) toast(success, resp.status === 202 ? 'info' : 'success');
    return true;
  } catch (_) {
    toast('未收到网关响应，请检查连接后重试。', 'error');
    return false;
  } finally {
    busy = false;
    renderAll();
    if (view === 'network') read(); else schedule();
  }
}

/* 乐观发送：先改 data 立即渲染，失败回滚 */
async function optimisticSend(apply, path, body, success, rollback) {
  if (!data) return;
  const prev = apply();
  renderAll();
  if (busy) { rollback(prev); renderAll(); return; }
  busy = true;
  ++serial;
  clearTimeout(timer);
  renderAll();
  try {
    const resp = await fetch(path, {
      method: 'POST',
      headers: { 'Content-Type': 'application/json' },
      body: JSON.stringify(body),
    });
    const result = await resp.json().catch(() => ({}));
    if (!resp.ok) { rollback(prev); toast(result.error || '操作失败', 'error'); return; }
    if (result.nodes) applyData(result);
    if (success) toast(success, 'success');
  } catch (_) {
    rollback(prev);
    toast('未收到网关响应，请检查连接后重试。', 'error');
  } finally {
    busy = false;
    renderAll();
    if (view === 'network') read(); else schedule();
  }
}

/* ---------------------------------------------------------------- 动作 */
const selectNode = (name) =>
  optimisticSend(
    () => { const prev = data.selected; data.selected = name; return prev; },
    '/api/select', { name },
    '已切换节点，新连接使用该节点。',
    (prev) => { data.selected = prev; }
  );

async function probeHostEgress(signal) {
  try {
    const resp = await fetch('/api/egress/probe', { cache: 'no-store', signal });
    if (!resp.ok) return { ok: false, usb: !!(data && data.usb), ms: 0 };
    const r = await resp.json();
    return { ok: !!r.ok, usb: !!r.usb, ms: Number(r.ms) || 0 };
  } catch (_) {
    return { ok: false, usb: !!(data && data.usb), ms: 0 };
  }
}

function hostProbeSummary(d) {
  const t = et();
  if (lastHostVerify) {
    return lastHostVerify.ok ? t.bootOk(lastHostVerify.ms) : t.bootFailHost;
  }
  const be = d && d.boot_egress;
  if (!be) return '—';
  if (be.state === 'pending') return t.bootPending;
  if (be.state === 'retrying') return t.bootRetrying;
  if (be.state === 'host') return t.bootOk(be.ms);
  if (be.state === 'wifi') return d.egress === 'wifi' ? t.bootFailWifi : t.bootFailHost;
  return '—';
}

function openHostEgressModal() {
  const t = et();
  const m = el('div', null, 'modal modal-wide');
  m.id = 'egressHostModal';
  m.setAttribute('role', 'dialog');
  m.setAttribute('aria-modal', 'true');
  m.setAttribute('aria-label', t.title);
  m.appendChild(el('div', t.title, 'm-head'));

  const body = el('div', null, 'm-body');
  body.appendChild(el('p', t.desc, ''));

  const probeRow = el('div', null, 'probe-row');
  probeRow.id = 'egressProbeRow';
  probeRow.appendChild(el('span', t.probeLabel, 'p-lbl'));
  const probeStatus = el('span', t.probing, 'badge info');
  probeStatus.id = 'egressProbeStatus';
  probeRow.appendChild(probeStatus);
  probeRow.appendChild(el('span', '', 'spacer'));
  const reprobeBtn = el('button', null, 'icon-btn sm');
  reprobeBtn.id = 'egressReprobeBtn';
  reprobeBtn.type = 'button';
  reprobeBtn.setAttribute('aria-label', t.reprobe);
  reprobeBtn.title = t.reprobe;
  reprobeBtn.appendChild(icon('i-refresh'));
  probeRow.appendChild(reprobeBtn);
  body.appendChild(probeRow);

  const recipe = el('div', null, 'recipe-box');
  recipe.id = 'egressNatRecipe';
  recipe.hidden = true;
  recipe.appendChild(el('div', t.recipeTitle, 'r-title'));
  const cmdRow = el('div', null, 'recipe-cmd');
  const cmdCode = el('code', NAT_RECIPE_CMD, 'mono');
  cmdCode.id = 'egressNatCmd';
  cmdRow.appendChild(cmdCode);
  const copyBtn = el('button', null, 'icon-btn sm');
  copyBtn.id = 'egressNatCopy';
  copyBtn.type = 'button';
  copyBtn.setAttribute('aria-label', t.recipeCopy);
  copyBtn.title = t.recipeCopy;
  copyBtn.appendChild(icon('i-copy'));
  copyBtn.addEventListener('click', () => copyText(NAT_RECIPE_CMD));
  cmdRow.appendChild(copyBtn);
  recipe.appendChild(cmdRow);
  recipe.appendChild(el('p', t.recipePrereq, 'recipe-prereq'));
  body.appendChild(recipe);

  const verifyRow = el('div', '', 'verify-row');
  verifyRow.id = 'egressVerifyRow';
  verifyRow.hidden = true;
  body.appendChild(verifyRow);
  m.appendChild(body);

  const foot = el('div', null, 'm-foot');
  const cancel = el('button', t.cancel, 'btn');
  cancel.id = 'egressModalCancel';
  cancel.type = 'button';
  const okBtn = el('button', t.confirm, 'btn primary');
  okBtn.id = 'egressModalConfirm';
  okBtn.type = 'button';
  foot.appendChild(cancel);
  foot.appendChild(okBtn);
  m.appendChild(foot);

  let closed = false;
  let confirming = false;
  let probeSeq = 0;
  let ac = null;

  const setProbeBadge = (state, text) => {
    probeStatus.className = 'badge ' + state;
    probeStatus.textContent = text;
  };

  const closeOverlay = openOverlay(m, () => {
    closed = true;
    if (ac) { ac.abort(); ac = null; }
  }, 'modal-root');

  const safeClose = () => {
    if (confirming || closed) return;
    closeOverlay();
  };
  cancel.addEventListener('click', safeClose);
  const entry = overlays[overlays.length - 1];
  if (entry) {
    entry.scrim.removeEventListener('click', entry.close);
    entry.scrim.addEventListener('click', safeClose);
    const origClose = entry.close;
    entry.close = () => { if (!confirming) origClose(); };
  }

  const runProbe = async () => {
    if (closed || confirming) return;
    const seq = ++probeSeq;
    if (ac) ac.abort();
    ac = typeof AbortController === 'function' ? new AbortController() : null;
    clearTimeout(timer);
    setProbeBadge('info', t.probing);
    reprobeBtn.disabled = true;
    reprobeBtn.classList.add('loading');
    const res = await probeHostEgress(ac ? ac.signal : undefined);
    if (closed || confirming || seq !== probeSeq) return;
    ac = null;
    reprobeBtn.disabled = false;
    reprobeBtn.classList.remove('loading');
    if (res.ok) {
      setProbeBadge('success', t.probeOk(res.ms));
      recipe.hidden = true;
    } else {
      setProbeBadge('danger', t.probeFail(res.usb));
      recipe.hidden = false;
    }
    if (!confirming) schedule();
  };

  reprobeBtn.addEventListener('click', runProbe);

  okBtn.addEventListener('click', async () => {
    if (confirming || closed || busy) return;
    confirming = true;
    busy = true;
    ++serial;
    clearTimeout(timer);
    if (ac) { ac.abort(); ac = null; }
    cancel.disabled = true;
    okBtn.disabled = true;
    okBtn.classList.add('loading');
    reprobeBtn.disabled = true;
    verifyRow.hidden = false;
    verifyRow.textContent = t.switching;
    let switched = false;
    try {
      const resp = await fetch('/api/egress', {
        method: 'POST',
        headers: { 'Content-Type': 'application/json' },
        body: JSON.stringify({ name: 'host' }),
      });
      const result = await resp.json().catch(() => ({}));
      if (!resp.ok) {
        if (result.nodes) applyData(result);
        toast(result.error || ('操作失败（HTTP ' + resp.status + '）'), 'error');
        confirming = false;
        busy = false;
        cancel.disabled = false;
        okBtn.disabled = false;
        okBtn.classList.remove('loading');
        reprobeBtn.disabled = false;
        verifyRow.hidden = true;
        renderAll();
        schedule();
        return;
      }
      if (result.nodes) applyData(result);
      else if (data) data.egress = 'host';
      switched = true;
      renderAll();

      verifyRow.textContent = t.verifying1;
      const p1 = await probeHostEgress();
      if (p1.ok) {
        lastHostVerify = { ok: true, ms: p1.ms, attempts: 1 };
        setProbeBadge('success', t.probeOk(p1.ms));
        recipe.hidden = true;
        verifyRow.textContent = t.verifyOk(p1.ms);
        toast(t.toastHostOk, 'success');
      } else {
        setProbeBadge('danger', t.probeFail(p1.usb));
        recipe.hidden = false;
        verifyRow.textContent = t.verifying2;
        await new Promise((r) => setTimeout(r, 1000));
        const p2 = await probeHostEgress();
        if (p2.ok) {
          lastHostVerify = { ok: true, ms: p2.ms, attempts: 2 };
          setProbeBadge('success', t.probeOk(p2.ms));
          recipe.hidden = true;
          verifyRow.textContent = t.verifyOk(p2.ms);
          toast(t.toastHostOk, 'success');
        } else {
          lastHostVerify = { ok: false, ms: p2.ms, attempts: 2 };
          setProbeBadge('danger', t.probeFail(p2.usb));
          recipe.hidden = false;
          verifyRow.textContent = t.verifyFail;
          toast(t.toastHostFail, 'warning');
        }
      }
    } catch (_) {
      toast('未收到网关响应，请检查连接后重试。', 'error');
      if (!switched) {
        confirming = false;
        busy = false;
        cancel.disabled = false;
        okBtn.disabled = false;
        okBtn.classList.remove('loading');
        reprobeBtn.disabled = false;
        verifyRow.hidden = true;
        renderAll();
        schedule();
        return;
      }
    } finally {
      if (switched) {
        confirming = false;
        busy = false;
        closeOverlay();
        renderAll();
        if (view === 'network') read(); else schedule();
      }
    }
  });

  runProbe();
}

const setEgress = (name) => {
  if (!data || data.egress === name || busy) return;
  if (data.egress === 'wifi' && name === 'host') {
    openHostEgressModal();
    return;
  }
  lastHostVerify = null;
  optimisticSend(
    () => { const prev = data.egress; data.egress = name; return prev; },
    '/api/egress', { name },
    name === 'wifi' ? et().toastWifiOk : '代理出口已保存。',
    (prev) => { data.egress = prev; }
  );
};

const setGproxy = (next) =>
  optimisticSend(
    () => { const prev = data.gproxy; data.gproxy = next; return prev; },
    '/api/gproxy', { gproxy: next },
    next ? '已开启全局代理，所有流量走节点。' : '已关闭全局代理，按分流规则路由。',
    (prev) => { data.gproxy = prev; }
  );

async function setAp(next) {
  if (!next) {
    const ok = await confirmDialog('关闭热点', '关闭配置热点？设备将无法再通过该热点接入配置页。', '关闭', false);
    if (!ok) { renderAll(); return; }
  }
  optimisticSend(
    () => { const prev = data.ap; data.ap = next; return prev; },
    '/api/ap', { on: next },
    next ? '已开启配置热点。' : '已关闭配置热点。',
    (prev) => { data.ap = prev; }
  );
}

const testAll = () => send('/api/test', { all: true }, '测速已启动。');
const testNode = (name) => send('/api/test', { name }, '测速已启动：' + name);

function saveRules() {
  const text = $('rules').value;
  const n = countRules(text);
  if (n > 256) { toast('规则超过 256 条（当前 ' + n + '），请精简后再保存。', 'error'); return; }
  send('/save', { rules: text }, '规则已保存。');
}

/* ---------------------------------------------------------------- 视图切换 */
function setView(v) {
  if (!['overview', 'nodes', 'routing', 'network'].includes(v)) return;
  view = v;
  for (const b of document.querySelectorAll('[data-view]')) {
    const on = b.getAttribute('data-view') === v;
    b.setAttribute('aria-selected', String(on));
    b.tabIndex = on ? 0 : -1;
  }
  for (const m of ['overview', 'nodes', 'routing', 'network']) {
    $('view-' + m).hidden = m !== v;
  }
  renderAll();
  clearTimeout(timer);
  read();
}

/* ---------------------------------------------------------------- 渲染：状态栏 */
function setPill(pill, state, text) {
  pill.querySelector('[data-dot]').className = 'dot ' + state;
  pill.querySelector('[data-val]').textContent = text;
}

function renderStatusBar() {
  const d = data;
  $('offlineBar').hidden = !offline;
  if (!d) return;
  setPill($('pillUsb'), d.usb ? 'on' : 'off', d.usb ? 'USB 已连接' : 'USB 断开');
  const nodeText = d.selected ? (d.selected + (d.active_ms > 0 ? ' · ' + d.active_ms + 'ms' : '')) : '未选节点';
  setPill($('pillNode'), d.selected ? 'on' : 'off', nodeText);
  setPill($('pillEgress'), egressUp(d) ? 'on' : 'off', paths[d.egress] || d.egress);

  $('errorBadge').hidden = !d.error;
  if (d.error) $('errorBadge').querySelector('[data-txt]').textContent = d.error;

  for (const id of ['gproxy', 'gproxyTopo', 'gproxyRouting']) {
    const s = $(id);
    if (s) { s.checked = !!d.gproxy; s.disabled = busy; }
  }

  const healthy = d.proxy === 'online' || d.proxy === 'ready';
  $('footUptime').textContent = fmtUptime(d.uptime_s);
  $('footDot').className = 'dot ' + (healthy ? 'on' : d.proxy === 'failed' ? 'off' : 'warn');
  const md = $('mobileDot');
  if (md) md.style.background = healthy ? 'var(--success)' : d.proxy === 'failed' ? 'var(--danger)' : 'var(--warning)';
}

/* ---------------------------------------------------------------- 渲染：总览 */
function setTopoNode(node, state, sub, active) {
  node.classList.remove('is-on', 'is-warn', 'is-off', 'is-active');
  node.classList.add(state === 'on' ? 'is-on' : state === 'warn' ? 'is-warn' : 'is-off');
  if (active) node.classList.add('is-active');
  const s = node.querySelector('[data-sub]');
  if (s) s.textContent = sub;
}
function setTopoLink(link, on) {
  link.classList.remove('on', 'off');
  link.classList.add(on ? 'on' : 'off');
}

function renderTopo() {
  const d = data;
  const up = egressUp(d);
  const proxyUp = d.proxy === 'online' || d.proxy === 'ready';

  setTopoNode($('topoClient'), d.usb || d.sta ? 'on' : 'off',
    d.usb ? 'USB 已连接' : d.sta ? 'Wi-Fi 接入' : '等待接入', false);
  setTopoLink($('topoL1'), d.usb || d.sta);

  setTopoNode($('topoGateway'), 'on', 'ESP32-S3 · 运行中', false);

  const egressDetail = d.egress === 'wifi'
    ? (d.ssid ? d.ssid : 'Wi-Fi')
    : (d.usb_ip ? d.usb_ip : '主机网络');
  setTopoNode($('topoEgress'), up ? 'on' : 'off', paths[d.egress] + ' · ' + egressDetail, false);
  setTopoLink($('topoL2'), up);

  const nodeSub = d.selected
    ? d.selected + (d.active_ms > 0 ? ' · ' + d.active_ms + 'ms' : d.selected && d.active_ms <= 0 ? ' · ' + latLabel(d.active_ms) : '')
    : '未选节点';
  setTopoNode($('topoNode'), proxyUp && d.selected ? 'on' : d.selected ? 'warn' : 'off', nodeSub, !!d.selected);
  setTopoLink($('topoL3'), proxyUp && !!d.selected);

  for (const segId of ['egressSeg', 'egressSeg2']) {
    for (const b of $(segId).querySelectorAll('[data-egress]')) {
      b.setAttribute('aria-pressed', String(b.getAttribute('data-egress') === d.egress));
    }
  }

  const hint = d.gproxy
    ? '全局代理已开启：所有流量经当前节点。'
    : '分流规则生效中：未命中规则的流量默认直连。';
  $('topoHint').textContent = hint;
}

function renderOverview() {
  const d = data;
  $('ovError').hidden = !d.error;
  if (d.error) $('ovErrorMsg').textContent = d.error;

  renderTopo();

  /* KPI 1 —— 当前节点 */
  $('kpiNode').textContent = d.selected || '未选节点';
  $('kpiNodeLat').textContent = latLabel(d.active_ms);
  $('kpiNodeLat').className = 'lat ' + latClass(d.active_ms);
  $('kpiNodeTest').disabled = busy || d.test.running || dlBusy(d) || !egressUp(d) || !d.selected;

  /* KPI 2 —— 代理服务 */
  const pm = { online: ['已收到代理响应', 'success'], ready: ['就绪', 'info'], off: ['未就绪', 'muted'], failed: ['上次连接失败', 'danger'] }[d.proxy] || ['—', 'muted'];
  fill($('kpiProxy'), el('span', pm[0], 'badge ' + pm[1]));
  fill($('kpiProxySub'),
    el('span', 'HTTP CONNECT / SOCKS5', 'badge muted'),
    el('span', '↓' + d.down_mbps + ' ↑' + d.up_mbps + ' Mbps', 'badge ' + (d.down_mbps + d.up_mbps > 0 ? 'info' : 'muted')));

  /* KPI 3 —— 上游链路 */
  $('kpiUpstream').textContent = d.egress === 'wifi' ? '自身 Wi-Fi' : 'USB 主机网络';
  fill($('kpiUpstreamSub'),
    el('span', 'USB ' + (d.usb ? '✓' : '✗'), 'badge ' + (d.usb ? 'success' : 'muted')),
    el('span', 'Wi-Fi ' + (d.sta ? '✓' : '✗'), 'badge ' + (d.sta ? 'success' : 'muted')));
  const linkInfo = d.egress === 'wifi' ? d.ssid : d.usb_ip;
  if (linkInfo) $('kpiUpstreamSub').appendChild(el('span', linkInfo, 'badge info'));
  if (!egressUp(d)) $('kpiUpstreamSub').appendChild(el('span', '链路断开', 'badge danger'));

  /* KPI 4 —— 系统健康 */
  $('kpiUptime').textContent = fmtUptime(d.uptime_s);
  $('kpiRules').textContent = countRules(d.rules) + '/256';
  const geoSrc = d.geoip && d.geoip.source === 'littlefs' ? 'GEOIP littlefs' : 'GEOIP embedded';
  fill($('kpiNvs'),
    el('span', geoSrc, 'badge ' + (d.geoip && d.geoip.source === 'littlefs' ? 'success' : 'muted')),
    el('span', d.has_url ? '订阅已存' : '订阅未导入', 'badge ' + (d.has_url ? 'info' : 'muted')));

  $('qaTestAll').disabled = busy || d.test.running || dlBusy(d) || !egressUp(d) || !d.node_count;
}

/* ---------------------------------------------------------------- 渲染：节点 */
function renderTypePills() {
  const counts = {};
  for (const ty of data.types) counts[ty] = (counts[ty] || 0) + 1;
  const types = Object.keys(counts);
  const box = $('typePills');
  clear(box);
  const mk = (label, val, cnt) => {
    const b = el('button', null, 'fpill');
    b.type = 'button';
    b.setAttribute('aria-pressed', String(typeFilter === val));
    b.appendChild(el('span', label, ''));
    b.appendChild(el('span', String(cnt), 'cnt'));
    b.addEventListener('click', () => { typeFilter = val; page = 0; renderNodes(); });
    box.appendChild(b);
  };
  mk('全部', '', data.node_count);
  for (const ty of types) mk(ty, ty, counts[ty]);
}

function filteredNodes() {
  const q = $('query').value.trim().toLowerCase();
  const sort = $('sort').value;
  let rows = data.nodes
    .map((name, i) => ({ name, type: data.types[i], ms: data.latency_ms[i] }))
    .filter((r) => (!typeFilter || typeFilter === r.type) && r.name.toLowerCase().includes(q));
  if (sort === 'name') {
    rows.sort((a, b) => a.name.localeCompare(b.name, 'zh-Hans-CN', { numeric: true }));
  } else if (sort !== 'source') {
    const rank = (ms) => (ms > 0 ? (sort === 'fast' ? ms : -ms) : 10000);
    rows.sort((a, b) => rank(a.ms) - rank(b.ms));
  }
  return rows;
}

function emptyState(title, sub) {
  const e = el('div', null, 'empty');
  e.appendChild(icon('i-empty'));
  e.appendChild(el('div', title, 't'));
  if (sub) e.appendChild(el('div', sub, 'd'));
  return e;
}

function testButton(name) {
  const b = el('button', null, 'btn sm');
  b.type = 'button';
  b.appendChild(icon('i-bolt'));
  b.appendChild(el('span', '测速', ''));
  b.disabled = busy || data.test.running || dlBusy(data) || !egressUp(data);
  b.addEventListener('click', (ev) => { ev.stopPropagation(); testNode(name); });
  return b;
}

function nodeCard(r) {
  const active = r.name === data.selected;
  const card = el('div', null, 'ncard' + (active ? ' is-active' : ''));
  card.setAttribute('role', 'button');
  card.tabIndex = 0;
  card.setAttribute('aria-pressed', String(active));
  card.title = r.name;

  const top = el('div', null, 'n-top');
  top.appendChild(el('span', r.name, 'n-name'));
  top.appendChild(el('span', r.type, 'badge muted'));
  card.appendChild(top);

  const latRow = el('div', null, 'n-lat');
  latRow.appendChild(el('span', latLabel(r.ms), 'lat ' + latClass(r.ms)));
  card.appendChild(latRow);

  const foot = el('div', null, 'n-foot');
  foot.appendChild(el('span', active ? '当前节点' : r.type, 'badge ' + (active ? 'info' : 'muted')));
  foot.appendChild(testButton(r.name));
  card.appendChild(foot);

  const activate = () => selectNode(r.name);
  card.addEventListener('click', activate);
  card.addEventListener('keydown', (ev) => {
    if (ev.key === 'Enter' || ev.key === ' ') { ev.preventDefault(); activate(); }
  });
  return card;
}

function nodeTable(rows) {
  const wrap = el('div', null, 'tbl-wrap');
  const tbl = el('table', null, 'tbl');
  const thead = el('thead');
  const hr = el('tr');
  for (const h of ['状态', '名称', '协议', '延迟', '操作']) hr.appendChild(el('th', h, ''));
  thead.appendChild(hr);
  tbl.appendChild(thead);

  const tb = el('tbody');
  for (const r of rows) {
    const active = r.name === data.selected;
    const tr = el('tr', null, active ? 'is-active' : '');
    const td0 = el('td');
    const st = el('span', null, 'st');
    st.appendChild(el('span', null, 'dot ' + (active ? 'on' : 'idle')));
    st.appendChild(el('span', active ? '当前' : '—', ''));
    td0.appendChild(st);
    tr.appendChild(td0);

    const td1 = el('td', null, 'c-name');
    td1.textContent = r.name;
    td1.title = r.name;
    tr.appendChild(td1);

    const td2 = el('td');
    td2.appendChild(el('span', r.type, 'badge muted'));
    tr.appendChild(td2);

    const td3 = el('td');
    td3.appendChild(el('span', latLabel(r.ms), 'lat ' + latClass(r.ms)));
    tr.appendChild(td3);

    const td4 = el('td');
    const act = el('div', null, 'c-act');
    act.appendChild(testButton(r.name));
    td4.appendChild(act);
    tr.appendChild(td4);

    tr.addEventListener('click', () => selectNode(r.name));
    tb.appendChild(tr);
  }
  tbl.appendChild(tb);
  wrap.appendChild(tbl);
  return wrap;
}

function renderNodeList(rows) {
  const host = $('nodeView');
  clear(host);
  if (!rows.length) {
    host.appendChild(emptyState(
      data.node_count ? '没有匹配的节点' : '暂无节点',
      data.node_count ? '换个协议或搜索词试试。' : '在「订阅管理」导入订阅，或确认 USB / Wi-Fi 上行已连接。'
    ));
    return;
  }
  const pages = Math.max(1, Math.ceil(rows.length / pageSize));
  page = Math.min(Math.max(0, page), pages - 1);
  const slice = rows.slice(page * pageSize, (page + 1) * pageSize);
  if (viewMode === 'grid') {
    const grid = el('div', null, 'node-grid');
    for (const r of slice) grid.appendChild(nodeCard(r));
    host.appendChild(grid);
  } else {
    host.appendChild(nodeTable(slice));
  }
}

function renderPager(rows) {
  const pages = Math.max(1, Math.ceil(rows.length / pageSize));
  page = Math.min(Math.max(0, page), pages - 1);
  $('pager').hidden = rows.length === 0;
  $('pageInfo').textContent = '第 ' + (page + 1) + ' / ' + pages + ' 页 · ' + rows.length + ' 条';
  $('prev').disabled = page === 0 || busy;
  $('next').disabled = page >= pages - 1 || busy;
}

function renderProgress() {
  const t = data.test;
  const show = t && t.total;
  $('progress').hidden = !show;
  if (!show) return;
  const pct = Math.round((t.done / t.total) * 100);
  let txt = (t.running ? '测速中 ' : '测速结束 ') + t.done + '/' + t.total + ' · 成功 ' + t.ok;
  if (t.elapsed_ms != null) txt += ' · 用时 ' + (t.elapsed_ms / 1000).toFixed(1) + 's';
  if (t.max_ms > 0) txt += ' · 峰值 ' + t.max_ms + 'ms';
  if (t.write_failed) txt += ' · 缓存写入失败';
  $('progressText').textContent = txt;
  $('progressFill').style.width = pct + '%';
  $('progressPct').textContent = pct + '%';
}

function renderNodes() {
  const d = data;
  $('nodeSummary').textContent = d.node_count + ' 个节点' + (d.selected ? ' · 当前 ' + d.selected : '') + (dlBusy(d, 'sub') ? ' · 订阅下载中…' : '');
  renderTypePills();
  $('queryClear').hidden = !$('query').value;
  $('testAll').disabled = busy || d.test.running || dlBusy(d) || !egressUp(d) || !d.node_count;
  renderProgress();
  const rows = filteredNodes();
  renderNodeList(rows);
  renderPager(rows);
}

/* ---------------------------------------------------------------- 渲染：路由 */
function renderRuleCount() {
  const n = countRules($('rules').value);
  const c = $('rulesCount');
  c.textContent = n + '/256';
  c.classList.toggle('over', n > 256);
  $('rulesSave').disabled = busy || n > 256;
}

function renderRuleList() {
  const q = $('rulesSearch').value.trim().toLowerCase();
  const lines = ruleLines($('rules').value);
  const host = $('ruleList');
  clear(host);
  let shown = 0;
  for (let i = 0; i < lines.length; i++) {
    const line = lines[i];
    if (q && !line.toLowerCase().includes(q)) continue;
    shown++;
    const parts = line.split(',');
    const isMatch = (parts[0] || '').trim().toUpperCase() === 'MATCH';
    const row = el('div', null, 'rl' + (isMatch ? ' bad' : ''));
    row.appendChild(el('span', String(i + 1), 'ix'));
    row.appendChild(el('span', (parts[0] || '').trim(), 'ty'));
    row.appendChild(el('span', parts.slice(1, -1).join(',') || (isMatch ? '—' : ''), 'vl'));
    row.appendChild(el('span', (parts[parts.length - 1] || '').trim(), 'ac'));
    row.title = line;
    row.addEventListener('click', () => {
      const ta = $('rules');
      const rawLines = ta.value.split('\n');
      let pos = 0;
      for (let k = 0; k < i; k++) pos += rawLines[k].length + 1;
      ta.focus();
      ta.setSelectionRange(pos, pos + rawLines[i].length);
      const lh = parseFloat(getComputedStyle(ta).lineHeight) || 21;
      ta.scrollTop = Math.max(0, i * lh - ta.clientHeight / 2);
    });
    host.appendChild(row);
  }
  host.hidden = shown === 0;
}

function renderRouting() {
  const d = data;
  $('gproxyRouting').checked = !!d.gproxy;
  $('gproxyRouting').disabled = busy;
  $('gproxyState').textContent = d.gproxy
    ? '已开启：所有流量强制走代理（旁路手填规则）。'
    : '已关闭：按下方手填规则分流，未命中默认直连。';

  const g = d.geoip;
  const dlState = dlOp(d);
  const dlGeoip = dlBusy(d, 'geoip');
  const anyDl = dlBusy(d);
  const testRun = !!(d.test && d.test.running);
  if (g) {
    const src = g.source === 'littlefs' ? 'littlefs 覆盖' : 'embedded 兜底';
    const badge = $('geoipState');
    const gErr = (dlState.kind === 'geoip' && dlState.state === 'failed' && dlState.error) || g.error;
    if (dlGeoip) {
      badge.textContent = '下载中…';
      badge.className = 'badge info';
      $('geoipDesc').textContent = '正在后台下载并更新 GEOIP 库…';
    } else {
      badge.textContent = src + '：' + g.v4 + ' IPv4 + ' + g.v6 + ' IPv6（共 ' + g.total + '）';
      badge.className = 'badge ' + (gErr ? 'danger' : g.source === 'littlefs' ? 'success' : 'muted');
      let desc = 'CN 网段命中后直连，降低延迟。';
      if (gErr) {
        desc = '上次下载失败：' + gErr;
      } else if (g.source === 'littlefs') {
        const recMap = {
          backup: '（已从缓存自动恢复）',
          embedded: '（已从内置库自动恢复）',
          manual: '（手动下载）',
        };
        if (recMap[g.recovery]) desc += recMap[g.recovery];
      }
      $('geoipDesc').textContent = desc;
    }
    if (!geoipDirty) $('geoipUrl').value = g.url || '';
  }
  $('geoipSave').classList.toggle('loading', dlGeoip);
  $('geoipSave').disabled = busy || anyDl || testRun;

  if (!rulesDirty) $('rules').value = d.rules;
  $('rulesBadge').hidden = !rulesDirty;
  renderRuleCount();
  renderRuleList();
}

/* ---------------------------------------------------------------- 渲染：网络与系统 */
function describe(dl, rows) {
  clear(dl);
  for (const [k, v] of rows) {
    dl.appendChild(el('dt', k, ''));
    dl.appendChild(el('dd', String(v), ''));
  }
}

function renderSaved() {
  const host = $('saved');
  clear(host);
  if (!data.saved.length) {
    host.appendChild(el('p', '尚未保存 Wi-Fi。点击「连接新 Wi-Fi」添加。', 'hint'));
    return;
  }
  const w = wifiOp(data);
  const wConn = w.state === 'connecting';
  for (const ssid of data.saved) {
    const active = ssid === data.ssid;
    const connectingThis = wConn && w.ssid === ssid;
    const row = el('div', null, 'wifi-item' + (active ? ' is-active' : ''));
    row.appendChild(el('span', ssid, 'w-name'));
    const act = el('div', null, 'w-actions');
    const conn = el('button', null, 'btn sm' + (active ? ' primary' : ''));
    conn.type = 'button';
    conn.textContent = active ? '✓ 已连接' : connectingThis ? '连接中…' : '连接';
    conn.disabled = busy || wConn || active;
    conn.addEventListener('click', () => send('/api/sta', { name: ssid }, '正在连接 ' + ssid + '…'));
    const del = el('button', null, 'icon-btn sm');
    del.type = 'button';
    del.setAttribute('aria-label', '删除 ' + ssid);
    del.appendChild(icon('i-trash'));
    del.disabled = busy || wConn;
    del.addEventListener('click', async () => {
      const ok = await confirmDialog('删除网络', '从已保存列表中删除「' + ssid + '」？', '删除', true);
      if (ok) send('/api/wifi_del', { name: ssid }, '已删除保存的网络 ' + ssid + '。');
    });
    act.appendChild(conn);
    act.appendChild(del);
    row.appendChild(act);
    host.appendChild(row);
  }
}

function renderAudit() {
  const host = $('audit');
  clear(host);
  const nvs = data.nvs;
  for (const key of Object.keys(auditKeys)) {
    const row = el('div', null, 'ar');
    row.appendChild(el('span', key, 'ak'));
    row.appendChild(el('span', auditKeys[key], 'al'));
    let state, cls;
    if (!nvs) { state = '读取中'; cls = 'muted'; }
    else if (nvs[key]) { state = '一致'; cls = 'success'; }
    else { state = '未存或不一致'; cls = 'danger'; }
    const st = el('span', null, 'badge ' + cls);
    st.appendChild(el('span', null, 'badge-dot'));
    st.appendChild(el('span', state, ''));
    row.appendChild(st);
    host.appendChild(row);
  }
}

function renderNetwork() {
  const d = data;
  for (const b of $('egressSeg2').querySelectorAll('[data-egress]')) {
    b.setAttribute('aria-pressed', String(b.getAttribute('data-egress') === d.egress));
  }

  $('usbState').textContent = d.usb ? 'USB 已连接' : 'USB 断开';
  $('usbState').className = 'badge ' + (d.usb ? 'success' : 'danger');
  describe($('usbInfo'), [
    ['USB 链路', d.usb ? '已连接' : '未连接'],
    ['网关 IP', d.usb_ip || '—'],
    ['当前出口', paths[d.egress] || d.egress],
    [et().rowLabel, hostProbeSummary(d)],
  ]);

  const w = wifiOp(d);
  const wConn = w.state === 'connecting';
  const wFail = w.state === 'failed' && !d.sta;
  const wifiBadge = $('wifiState');
  if (wConn) {
    wifiBadge.textContent = '正在连接 ' + (w.ssid || 'Wi-Fi') + '…';
    wifiBadge.className = 'badge info';
  } else if (wFail) {
    wifiBadge.textContent = '连接失败';
    wifiBadge.className = 'badge danger';
  } else {
    wifiBadge.textContent = d.sta ? '已连接' : d.saved.length ? '等待配网' : '未配网';
    wifiBadge.className = 'badge ' + (d.sta ? 'success' : 'muted');
  }
  describe($('wifiInfo'), [
    ['状态', wConn ? ('正在连接 ' + (w.ssid || '…')) : wFail ? ('连接失败：' + (w.error || '未知错误')) : (d.sta ? '已连接' : '断开')],
    ['SSID', d.ssid || (wConn ? w.ssid : '') || '—'],
    ['IP', d.ip || '—'],
  ]);
  $('staDisc').disabled = busy || (!d.sta && !wConn);
  $('wifiNew').disabled = busy || wConn;
  renderSaved();

  $('ap').checked = !!d.ap;
  $('ap').disabled = busy;
  $('apState').textContent = d.ap ? '已开启' : '已关闭';
  $('apState').className = 'badge ' + (d.ap ? 'success' : 'muted');
  $('apDesc').textContent = d.ap
    ? '设备可通过网关热点接入配置页。'
    : '通过 USB 或局域网 Wi-Fi 访问配置页。';
  const apSsid = d.ap && d.ap_ssid ? d.ap_ssid : '';
  const apKey = d.ap && d.ap_key ? d.ap_key : '';
  $('apSsid').textContent = apSsid || '—';
  $('apKey').textContent = apKey || '—';
  $('apCopySsid').disabled = !apSsid;
  $('apCopyKey').disabled = !apKey;

  describe($('sysInfo'), [
    ['运行时间', fmtUptime(d.uptime_s) + '（' + d.uptime_s + ' 秒）'],
    ['代理状态', proxyHealth[d.proxy] || d.proxy],
    ['启动方式', d.power_on ? '上电启动' : '复位 / 其他'],
    ['实时速率', '↓' + d.down_mbps + ' ↑' + d.up_mbps + ' Mbps'],
    ['最近错误', d.error || '无'],
  ]);

  renderAudit();
  $('auditWrap').hidden = !d.nvs;
}

/* ---------------------------------------------------------------- 总渲染 */
function renderAll() {
  renderStatusBar();
  if (!data) return;
  if (view === 'overview') renderOverview();
  else if (view === 'nodes') renderNodes();
  else if (view === 'routing') renderRouting();
  else renderNetwork();
  if (subDrawerSync) subDrawerSync();
}

/* ---------------------------------------------------------------- 抽屉：订阅 */
function openSubscriptionDrawer() {
  const d = openDrawer('订阅管理', () => { subDrawerSync = null; });
  const b = d.body;
  b.appendChild(el('p', '导入 Clash 订阅（仅解析节点列表 proxies:）。导入后可在节点页选择节点。', 'hint'));

  const f = el('div', null, 'field');
  f.appendChild(el('label', '订阅地址', ''));
  const inp = el('input', null, 'input');
  inp.type = 'url';
  inp.placeholder = 'https://sub.example.com/api/file/clash';
  inp.spellcheck = false;
  inp.autocomplete = 'off';
  f.appendChild(inp);
  b.appendChild(f);

  const keepRow = el('label', null, 'row');
  keepRow.style.cssText = 'align-items:center;gap:8px;color:var(--tx-2);font-size:13px;cursor:pointer';
  const keep = el('input', null, '');
  keep.type = 'checkbox';
  keepRow.appendChild(keep);
  keepRow.appendChild(el('span', '仅本次导入，不覆盖已存地址', ''));
  b.appendChild(keepRow);

  const row = el('div', null, 'row');
  const importBtn = el('button', null, 'btn primary');
  importBtn.type = 'button';
  importBtn.appendChild(icon('i-export'));
  importBtn.appendChild(el('span', '导入订阅', ''));
  const refreshBtn = el('button', null, 'btn');
  refreshBtn.type = 'button';
  refreshBtn.appendChild(icon('i-refresh'));
  refreshBtn.appendChild(el('span', '刷新订阅', ''));
  row.appendChild(importBtn);
  row.appendChild(refreshBtn);
  b.appendChild(row);

  const dlStatus = el('p', '', 'hint');
  dlStatus.hidden = true;
  b.appendChild(dlStatus);

  const sync = () => {
    const dState = dlOp(data);
    const isSubDl = dState.kind === 'sub' && dState.state === 'downloading';
    const anyDl = dState.state === 'downloading';
    const testRun = !!(data && data.test && data.test.running);
    if (!busy && !isSubDl) subAction = '';
    const loadingAction = isSubDl || busy;
    importBtn.classList.toggle('loading', loadingAction && subAction === 'import');
    refreshBtn.classList.toggle('loading', loadingAction && subAction === 'refresh');
    importBtn.disabled = busy || anyDl || testRun;
    refreshBtn.disabled = busy || anyDl || testRun || !(data && data.has_url);
    if (isSubDl) {
      dlStatus.hidden = false;
      dlStatus.textContent = '正在下载并解析订阅…';
    } else if (dState.kind === 'sub' && dState.state === 'failed' && dState.error) {
      dlStatus.hidden = false;
      dlStatus.textContent = '上次失败：' + dState.error;
    } else {
      dlStatus.hidden = true;
    }
  };
  subDrawerSync = sync;
  sync();

  importBtn.addEventListener('click', async () => {
    const url = inp.value.trim();
    if (!url) { toast('请输入订阅地址', 'warning'); inp.focus(); return; }
    subAction = 'import';
    importBtn.classList.add('loading');
    importBtn.disabled = true;
    await send('/save', keep.checked ? { sub_url: url, keep_url: true } : { sub_url: url }, '正在下载订阅…');
  });
  refreshBtn.addEventListener('click', async () => {
    subAction = 'refresh';
    refreshBtn.classList.add('loading');
    refreshBtn.disabled = true;
    await send('/save', {}, '正在刷新订阅…');
  });
  inp.addEventListener('keydown', (ev) => {
    if (ev.key === 'Enter') { ev.preventDefault(); importBtn.click(); }
  });
}

/* ---------------------------------------------------------------- 抽屉：Wi-Fi */
function openWifiDrawer() {
  const d = openDrawer('连接新 Wi-Fi');
  const b = d.body;
  b.appendChild(el('p', '连接 2.4 GHz Wi-Fi 并保存到网关。', 'hint'));

  const f1 = el('div', null, 'field');
  f1.appendChild(el('label', '网络名称 (SSID)', ''));
  const ssid = el('input', null, 'input');
  ssid.type = 'text';
  ssid.placeholder = 'MyWiFi';
  ssid.autocomplete = 'off';
  f1.appendChild(ssid);
  b.appendChild(f1);

  const f2 = el('div', null, 'field');
  f2.appendChild(el('label', '密码', ''));
  const pw = el('input', null, 'input');
  pw.type = 'password';
  pw.placeholder = '密码（开放网络留空）';
  pw.autocomplete = 'off';
  f2.appendChild(pw);
  b.appendChild(f2);

  const submit = el('button', null, 'btn primary');
  submit.type = 'button';
  submit.appendChild(icon('i-wifi'));
  submit.appendChild(el('span', '连接并保存', ''));
  const doSubmit = async () => {
    const name = ssid.value.trim();
    if (!name) { toast('请输入 SSID', 'warning'); ssid.focus(); return; }
    submit.classList.add('loading');
    submit.disabled = true;
    const ok = await send('/save', { ssid: name, password: pw.value }, '正在连接 ' + name + '…');
    submit.classList.remove('loading');
    submit.disabled = false;
    if (ok) d.close();
  };
  submit.addEventListener('click', doSubmit);
  const actRow = el('div', null, 'row');
  actRow.appendChild(submit);
  b.appendChild(actRow);
  pw.addEventListener('keydown', (ev) => { if (ev.key === 'Enter') { ev.preventDefault(); doSubmit(); } });
}

/* ---------------------------------------------------------------- 键盘 */
function onKeydown(e) {
  if (e.key === 'Escape' && overlays.length) {
    overlays[overlays.length - 1].close();
    return;
  }
  const t = e.target;
  const typing = t && (t.tagName === 'INPUT' || t.tagName === 'TEXTAREA' || t.tagName === 'SELECT' || t.isContentEditable);
  if (e.key === '/' && !typing) {
    e.preventDefault();
    if (view !== 'nodes') setView('nodes');
    $('query').focus();
    $('query').select();
    return;
  }
  if ((e.metaKey || e.ctrlKey) && (e.key === 's' || e.key === 'S')) {
    e.preventDefault();
    saveRules();
  }
}

/* ---------------------------------------------------------------- 初始化 */
function init() {
  /* 视图 tab（侧栏 + 底部） */
  for (const list of [$('nav'), $('bottomtab')]) {
    const items = [...list.querySelectorAll('[data-view]')];
    for (const b of items) {
      b.addEventListener('click', () => setView(b.getAttribute('data-view')));
      b.addEventListener('keydown', (e) => {
        const i = items.indexOf(b);
        let n = -1;
        if (e.key === 'ArrowRight' || e.key === 'ArrowDown') n = (i + 1) % items.length;
        else if (e.key === 'ArrowLeft' || e.key === 'ArrowUp') n = (i + items.length - 1) % items.length;
        else if (e.key === 'Home') n = 0;
        else if (e.key === 'End') n = items.length - 1;
        if (n < 0) return;
        e.preventDefault();
        items[n].focus();
        setView(items[n].getAttribute('data-view'));
      });
    }
  }

  /* 主题 */
  $('themeToggle').addEventListener('click', toggleTheme);
  $('themeToggleM').addEventListener('click', toggleTheme);

  /* 复制 */
  for (const id of ['copyProxy', 'copyProxyM', 'kpiProxyCopy']) {
    $(id).addEventListener('click', () => copyText(proxyAddress));
  }
  $('apCopySsid').addEventListener('click', () => {
    if (data && data.ap && data.ap_ssid) copyText(data.ap_ssid);
  });
  $('apCopyKey').addEventListener('click', () => {
    if (data && data.ap && data.ap_key) copyText(data.ap_key);
  });

  /* 全局代理开关 ×3 */
  for (const id of ['gproxy', 'gproxyTopo', 'gproxyRouting']) {
    $(id).addEventListener('change', (e) => setGproxy(e.target.checked));
  }

  /* 出口分段 ×2 */
  for (const segId of ['egressSeg', 'egressSeg2']) {
    for (const b of $(segId).querySelectorAll('[data-egress]')) {
      b.addEventListener('click', () => setEgress(b.getAttribute('data-egress')));
    }
  }

  /* 热点开关 */
  $('ap').addEventListener('change', (e) => setAp(e.target.checked));

  /* 测速 */
  $('testAll').addEventListener('click', testAll);
  $('qaTestAll').addEventListener('click', testAll);
  $('kpiNodeTest').addEventListener('click', () => { if (data && data.selected) testNode(data.selected); });

  /* 快捷操作 */
  $('qaNodes').addEventListener('click', () => setView('nodes'));
  $('qaAudit').addEventListener('click', () => setView('network'));

  /* 节点工具条 */
  $('query').addEventListener('input', () => { page = 0; $('queryClear').hidden = !$('query').value; renderNodes(); });
  $('queryClear').addEventListener('click', () => {
    $('query').value = ''; page = 0; $('queryClear').hidden = true; renderNodes(); $('query').focus();
  });
  $('sort').addEventListener('change', () => { page = 0; renderNodes(); });
  for (const b of $('viewToggle').querySelectorAll('[data-view-mode]')) {
    b.addEventListener('click', () => {
      viewMode = b.getAttribute('data-view-mode');
      for (const x of $('viewToggle').querySelectorAll('[data-view-mode]')) {
        x.setAttribute('aria-pressed', String(x === b));
      }
      page = 0;
      renderNodes();
    });
  }
  $('prev').addEventListener('click', () => { page--; renderNodes(); });
  $('next').addEventListener('click', () => { page++; renderNodes(); });
  $('subDrawerBtn').addEventListener('click', openSubscriptionDrawer);

  /* 路由 */
  $('rules').addEventListener('input', () => { rulesDirty = true; $('rulesBadge').hidden = false; renderRuleCount(); renderRuleList(); });
  $('rulesSearch').addEventListener('input', renderRuleList);
  $('rulesSave').addEventListener('click', saveRules);
  $('rulesRevert').addEventListener('click', () => {
    rulesDirty = false;
    $('rulesBadge').hidden = true;
    if (data) $('rules').value = data.rules;
    renderRuleCount();
    renderRuleList();
    toast('已还原为已保存的规则。', 'info');
  });
  $('geoipUrl').addEventListener('input', () => { geoipDirty = true; });
  $('geoipForm').addEventListener('submit', (e) => {
    e.preventDefault();
    geoipDirty = false;
    send('/api/geoip', { geoip_url: $('geoipUrl').value.trim() }, '正在下载 GEOIP…');
  });

  /* 网络 */
  $('wifiNew').addEventListener('click', openWifiDrawer);
  $('staDisc').addEventListener('click', () => send('/api/sta_disc', {}, '已断开 Wi-Fi 连接。'));
  $('auditBtn').addEventListener('click', () => { clearTimeout(timer); read(); });

  /* 全局键盘 + 可见性 */
  document.addEventListener('keydown', onKeydown);
  document.addEventListener('visibilitychange', () => {
    if (!document.hidden) { clearTimeout(timer); read(); }
  });

  setView('overview');
}

if (document.readyState === 'loading') {
  document.addEventListener('DOMContentLoaded', init);
} else {
  init();
}