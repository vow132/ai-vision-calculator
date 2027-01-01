#pragma once
#include <Arduino.h>
#include <WiFi.h>
#include <WebServer.h>
#include <DNSServer.h>
#include <Update.h>
#include "config.h"
#include "storage.h"
#include "battery.h"
#include "camera_hal.h"
#include "net_ai.h"

static WebServer* adminServer   = nullptr;
static DNSServer  dnsServer;
static bool       serverRunning = false;
static String     otaErrorMsg   = "";
static bool       otaStarted    = false;

// ==================== 手机端管理后台（纯箭头函数 + 模型名内嵌下拉选择 + 无限Token + 实时预览） ====================
const char ADMIN_HTML[] PROGMEM = R"rawliteral(
<!DOCTYPE html>
<html lang="zh-CN">
<head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1">
<title>奶龙计算器</title>
<style>
  * { box-sizing: border-box; }
  body { font-family: -apple-system, BlinkMacSystemFont, "Segoe UI", sans-serif; margin: 0; padding: 14px; background: #f3f5f8; color: #1f2937; }
  h1 { font-size: 20px; margin: 0 0 8px; }
  .bar { display: flex; justify-content: space-between; align-items: center; background: #e0f2fe; color: #0369a1; border-radius: 10px; padding: 8px 12px; font-size: 13px; margin-bottom: 12px; }
  .card { background: #fff; border-radius: 12px; padding: 14px; margin-bottom: 12px; box-shadow: 0 1px 3px rgba(0,0,0,.08); }
  .card h2 { font-size: 15px; margin: 0 0 10px; color: #111827; border-bottom: 1px solid #e5e7eb; padding-bottom: 6px; }
  label { display: block; font-size: 13px; color: #4b5563; margin: 8px 0 4px; }
  input, textarea, select { width: 100%; padding: 8px 10px; border: 1px solid #d1d5db; border-radius: 8px; font-size: 14px; background: #fff; }
  input:disabled { background: #f3f4f6; color: #9ca3af; }
  textarea { min-height: 88px; resize: vertical; }
  .row { display: flex; gap: 8px; }
  .row > div { flex: 1; }
  .lblrow { display: flex; justify-content: space-between; align-items: center; margin: 8px 0 4px; }
  .lblrow label { margin: 0; }
  .linkbtn { border: none; background: none; color: #2563eb; font-size: 12px; font-weight: 600; padding: 0; cursor: pointer; }
  .btn { display: inline-block; padding: 9px 14px; border: none; border-radius: 8px; font-size: 14px; font-weight: 600; cursor: pointer; background: #2563eb; color: #fff; margin-top: 8px; }
  .btn.sec { background: #e5e7eb; color: #111827; }
  .btn.ok  { background: #059669; }
  .btn.warn{ background: #d97706; }
  .btn.err { background: #dc2626; }
  .btn.sm  { padding: 6px 10px; font-size: 12px; margin-right: 6px; margin-top: 6px; }
  .btn.active { background: #2563eb; color: #fff; }
  .chk { display: flex; align-items: center; gap: 6px; margin-top: 8px; font-size: 14px; }
  .chk input { width: auto; }
  #msg { position: sticky; top: 8px; z-index: 9; padding: 10px 12px; border-radius: 8px; display: none; font-size: 13px; margin-bottom: 10px; }
  #camImg { width: 100%; border-radius: 8px; border: 1px solid #d1d5db; display: none; margin-top: 8px; }
  .hist, .logbox { background: #f9fafb; border: 1px solid #e5e7eb; border-radius: 8px; padding: 8px; margin-top: 8px; font-size: 12px; white-space: pre-wrap; word-break: break-all; }
  .logbox { max-height: 180px; overflow-y: auto; font-family: monospace; }
  .muted { font-size: 12px; color: #6b7280; }
</style>
</head>
<body>
<h1>奶龙计算器</h1>
<div class="bar">
  <span id="batStat">电量检测中...</span>
  <button class="btn sec sm" style="margin:0" onclick="window.refreshBat()">刷新电量</button>
</div>
<div class="muted" id="sysDiag" style="margin:-6px 0 10px;padding:0 2px">固件诊断加载中...</div>
<div id="msg"></div>

<div class="card" id="pinCard" style="display:none">
  <h2>安全验证</h2>
  <label>请输入管理密码（PIN）后继续操作</label>
  <input id="authPin" type="password" placeholder="输入管理密码">
  <button class="btn" onclick="window.unlock()">解锁后台</button>
</div>

<div class="card">
  <h2>1. Wi-Fi 设置（3 组自动切换，密码不回传明文）</h2>
  <div class="row"><div><label>Wi-Fi 1 名称</label><input id="w_s0"></div><div><label>密码 1</label><input id="w_p0" type="password"></div></div>
  <div class="row"><div><label>Wi-Fi 2 名称</label><input id="w_s1"></div><div><label>密码 2</label><input id="w_p1" type="password"></div></div>
  <div class="row"><div><label>Wi-Fi 3 名称</label><input id="w_s2"></div><div><label>密码 3</label><input id="w_p2" type="password"></div></div>
  <div class="muted" id="wifiStat" style="margin-top:6px">Wi-Fi 状态检查中...</div>
</div>

<div class="card">
  <h2>2. AI 接口与模型（3 组快捷槽位 + 一键获取模型）</h2>
  <div style="margin-bottom:6px">
    <button id="ab0" class="btn sec sm" onclick="window.switchApiSlot(0)">接口 1</button>
    <button id="ab1" class="btn sec sm" onclick="window.switchApiSlot(1)">接口 2</button>
    <button id="ab2" class="btn sec sm" onclick="window.switchApiSlot(2)">接口 3</button>
  </div>
  <label>槽位备注名</label>
  <input id="a_name" placeholder="例如：主力中转 / Gemini / 本地Ollama">
  <label>API 接口地址（OpenAI 兼容 /v1/chat/completions）</label>
  <input id="a_url" placeholder="https://xxx.com/v1/chat/completions">
  <label>API Key（留空表示保留当前槽位已有 Key）</label>
  <input id="a_key" type="password" placeholder="sk-...">
  <div class="lblrow">
    <label>模型名称（拉取后直接在此处下拉选择）</label>
    <button id="modelModeBtn" class="linkbtn" style="display:none" onclick="window.toggleModelInputMode()">手动输入</button>
  </div>
  <input id="a_model" placeholder="例如 deepseek-flash / gpt-4o / gemini-2.5-flash">
  <select id="a_model_sel" style="display:none" onchange="window.onModelSelect()"></select>
  <div class="row" style="align-items:center">
    <div><button class="btn sec" style="width:100%" onclick="window.fetchModels()">自动获取模型列表</button></div>
    <div><button class="btn sec" style="width:100%" onclick="window.testApi()">测试当前接口</button></div>
  </div>
  <div id="testOut" class="muted" style="margin-top:6px"></div>
  <div class="row" style="margin-top:6px">
    <div><label>最大回复 Token</label><input id="mtok" type="number" min="100" max="32000" value="2000"></div>
    <div><label>超时秒数</label><input id="tout" type="number" min="10" max="120" value="60"></div>
  </div>
  <label class="chk"><input type="checkbox" id="utok" onchange="window.syncUtokUi()"> 最大回复 Token 无限制（不传 max_tokens，防止思考模型截断）</label>
  <label class="chk"><input type="checkbox" id="ihd"> 高清识图模式（附加 detail: high，小字试卷推荐）</label>
  <div class="row">
    <label class="chk"><input type="checkbox" id="hthk"> 只显示最终答案（隐藏思考过程）</label>
    <label class="chk"><input type="checkbox" id="ncth"> 关闭云端思考（报400则取消勾选）</label>
  </div>
</div>

<div class="card">
  <h2>3. 全学科 AI 风格与提示词（数学/伦理/常识通用）</h2>
  <div>
    <button id="pb0" class="btn sec sm" onclick="window.setPreset(0)">全科极简版(默认)</button>
    <button id="pb1" class="btn sec sm" onclick="window.setPreset(1)">全科分步解析</button>
    <button id="pb2" class="btn sec sm" onclick="window.setPreset(2)">纯英文简洁版</button>
    <button id="pb3" class="btn sec sm" onclick="window.setPreset(3)">中英小测逐句版</button>
  </div>
  <div class="lblrow">
    <label>系统提示词</label>
    <span id="prmCnt" class="muted">0 / 2000 字节</span>
  </div>
  <textarea id="prm" oninput="window.updatePrmCount()"></textarea>
</div>

<div class="card">
  <h2>4. 镜头调焦、防抖、休眠与电量校准</h2>
  <label>拍照分辨率（支持实时切换预览，UXGA 最推荐）</label>
  <select id="cres">
    <option value="0">XGA 1024×768（省流·上传最快）</option>
    <option value="1">SXGA 1280×1024（均衡清晰）</option>
    <option value="2">UXGA 1600×1200（默认推荐·小字清晰）</option>
    <option value="3">QXGA 2048×1536（300万最高·上传略慢）</option>
  </select>
  <label>试卷色彩模式（低饱和/纯黑白可显著降低噪点并加快上传）</label>
  <select id="ccol">
    <option value="0">标准彩色（适合带彩图题目）</option>
    <option value="1">低饱和试卷（默认推荐·去色噪）</option>
    <option value="2">纯黑白试卷（极致白纸黑字锐度）</option>
  </select>
  <div class="row">
    <label class="chk"><input type="checkbox" id="hmir"> 水平镜像 (hmirror)</label>
    <label class="chk"><input type="checkbox" id="vflp"> 垂直翻转 (vflip)</label>
  </div>
  <div class="row">
    <label class="chk"><input type="checkbox" id="ashk"> 防抖三帧择优拍照</label>
    <label class="chk"><input type="checkbox" id="cfsh"> 暗光优先快门防糊（8x增益+降噪）</label>
  </div>
  <div class="row">
    <div><label>无操作回 0. 休眠(秒，0=关)</label><input id="slp" type="number" min="0" max="600"></div>
    <div><label>空闲深度休眠(分，0=关，BOOT唤醒)</label><input id="dslp" type="number" min="0" max="60"></div>
  </div>
  <div class="row">
    <div><label>对比度 (-2~2)</label><input id="cont" type="number" min="-2" max="2"></div>
    <div><label>锐度 (-2~2)</label><input id="shrp" type="number" min="-2" max="2"></div>
  </div>
  <div class="row">
    <div><label>墨水屏 X 偏移 (px)</label><input id="ox" type="number" min="-30" max="30"></div>
    <div><label>墨水屏 Y 偏移 (px)</label><input id="oy" type="number" min="-30" max="30"></div>
  </div>
  <div class="row">
    <div><label>电量分压校准系数（两颗100kΩ默认2.00）</label><input id="bdiv" type="number" step="0.01" min="1.5" max="3.0"></div>
  </div>
  <div style="margin-top:4px">
    <button class="btn sec sm" onclick="window.snap()">拍一张实时图</button>
    <button id="liveSnapBtn" class="btn sec sm" onclick="window.toggleLiveSnap()">开启连续调焦</button>
    <button class="btn sec sm" onclick="window.resetSnapPeak()">重置峰值</button>
  </div>
  <div id="snapMeta" class="muted" style="margin-top:6px">提示：拧镜头对焦时开启「连续调焦」，同一画面 JPEG 体积（KB）越大代表越清晰。</div>
  <img id="camImg" />
</div>

<div class="card">
  <h2>5. 安全设置与配置备份</h2>
  <div class="row">
    <div><label>后台热点名称</label><input id="ap_s"></div>
    <div><label>热点密码(至少8位,留空不改)</label><input id="ap_p" type="password"></div>
  </div>
  <label>管理页面 PIN 码（可选，留空=不锁定；填 CLEAR 可清除）</label>
  <input id="pin_new" type="password" placeholder="留空不修改">
  <div class="row">
    <div><button class="btn sec" style="width:100%" onclick="window.exportCfg()">导出配置 JSON</button></div>
    <div><button class="btn sec" style="width:100%" onclick="document.getElementById('impFile').click()">导入配置 JSON</button></div>
  </div>
  <input id="impFile" type="file" accept=".json" style="display:none" onchange="window.importCfg(event)">
</div>

<div class="card">
  <h2>6. 运行日志与最近 5 条历史（免插线排错）</h2>
  <button class="btn sec sm" onclick="window.loadLogs()">刷新运行日志</button>
  <button class="btn sec sm" onclick="window.loadHist()">刷新历史记录</button>
  <div id="logBox" class="logbox">点击「刷新运行日志」查看...</div>
  <div id="histBox" class="muted" style="margin-top:6px">暂无记录</div>
</div>

<div class="card">
  <h2>7. 无线 OTA 升级与恢复出厂</h2>
  <div class="muted">在 Arduino IDE 点「项目 → 导出已编译的二进制文件」，选择 .ino.bin 上传。</div>
  <input id="otaFile" type="file" accept=".bin" style="margin-top:8px">
  <div class="row">
    <div><button class="btn warn" style="width:100%" onclick="window.uploadOta()">上传固件并无线升级</button></div>
    <div><button class="btn err" style="width:100%" onclick="window.factoryReset()">清空配置恢复出厂</button></div>
  </div>
  <div id="otaStat" class="muted" style="margin-top:6px"></div>
</div>

<div class="card">
  <button class="btn" onclick="window.save(false)">仅保存配置</button>
  <button class="btn ok" onclick="window.save(true)">保存并重启（回到普通计算器）</button>
</div>

<script>
  const PRESETS = [
    "请识别图片中的题目（支持数学、理化、伦理、概念、选择或简答题）。禁止使用Markdown和LaTeX符号，只用纯文本和普通符号(+ - × ÷ ^ √ =)。先直接给出最终答案或选项，再用1~2行写出核心公式或关键依据，总字数严格控制在100字以内。",
    "请识别图片中的题目（不限学科，含计算、伦理、概念、选择与问答）。禁止使用Markdown和LaTeX符号，只用纯文本符号。先给出最终答案或结论，再分2~3点简明写出核心推导步骤或论点依据，不要废话，控制在180字以内。",
    "Identify and answer the question in the image (any subject: math, science, ethics, theory, or multiple-choice). No Markdown or LaTeX; plain text only. Give the final answer first, followed by 2-3 crisp quiz-style key points in under 80 English words.",
    "请识别图片中的题目（数学、理化、伦理、概念或选择题通用），按「课堂小测简答得分点」风格作答，禁止长篇大论、禁止Markdown和LaTeX，只用纯文本。严格采用「一句简明英文 + 换行一句对应中文翻译」输出，共写2~4组：第1组直接给出明确答案或核心结论，后1~3组只写最关键的得分依据或核心步骤，每句英文控制在15词以内，总字数控制在180字以内。"
  ];
  let curPreset = 0;
  let curApi = 0;
  let apiCache = [
    { name: '接口 1', url: '', hasKey: false, key: '', model: '', models: [] },
    { name: '接口 2', url: '', hasKey: false, key: '', model: '', models: [] },
    { name: '接口 3', url: '', hasKey: false, key: '', model: '', models: [] }
  ];
  let modelUseSelect = false;
  let sessionPin = '';
  let lastSnapUrl = '';
  let liveSnapActive = false;
  let liveSnapTimer = null;
  let snapBusy = false;
  let snapPeakBytes = 0;
  const escHtml = (s) => String(s).replace(/&/g,'&amp;').replace(/</g,'&lt;').replace(/>/g,'&gt;').replace(/"/g,'&quot;');
  const headersWithPin = () => sessionPin ? { 'X-Admin-Pin': sessionPin } : {};
  const tip = (t, ok = true) => {
    const m = document.getElementById('msg');
    m.textContent = t;
    m.style.display = 'block';
    m.style.background = ok ? '#dcfce7' : '#fee2e2';
    m.style.color = ok ? '#166534' : '#991b1b';
  };
  const stopLiveSnap = () => {
    liveSnapActive = false;
    if (liveSnapTimer) {
      clearTimeout(liveSnapTimer);
      liveSnapTimer = null;
    }
    const b = document.getElementById('liveSnapBtn');
    if (b) {
      b.textContent = '开启连续调焦';
      b.className = 'btn sec sm';
    }
  };
  window.toggleLiveSnap = () => {
    if (liveSnapActive) {
      stopLiveSnap();
      return;
    }
    liveSnapActive = true;
    const b = document.getElementById('liveSnapBtn');
    if (b) {
      b.textContent = '停止连续调焦';
      b.className = 'btn sm active';
    }
    window.snap();
  };
  window.resetSnapPeak = () => {
    snapPeakBytes = 0;
    const meta = document.getElementById('snapMeta');
    if (meta) meta.textContent = '已重置清晰度峰值，点击拍照或开启连续调焦重新测量。';
  };
  window.updatePrmCount = () => {
    const n = new TextEncoder().encode(document.getElementById('prm').value || '').length;
    const el = document.getElementById('prmCnt');
    if (el) {
      el.textContent = n + ' / 2000 字节';
      el.style.color = (n > 2000) ? '#dc2626' : '#6b7280';
    }
    return n;
  };
  const highlightPreset = (idx) => {
    curPreset = idx;
    for (let i = 0; i < 4; i++) {
      const b = document.getElementById('pb' + i);
      if (b) b.className = (i === idx) ? 'btn sm active' : 'btn sec sm';
    }
  };
  window.syncUtokUi = () => {
    const unlim = document.getElementById('utok').checked;
    const m = document.getElementById('mtok');
    m.disabled = unlim;
    m.placeholder = unlim ? '无限制（不截断）' : '2000';
  };
  const renderModelControl = (useSelect) => {
    const inp = document.getElementById('a_model');
    const sel = document.getElementById('a_model_sel');
    const btn = document.getElementById('modelModeBtn');
    const list = apiCache[curApi].models || [];
    const curVal = apiCache[curApi].model || '';
    if (useSelect && list.length > 0) {
      modelUseSelect = true;
      let opts = '';
      if (curVal && list.indexOf(curVal) < 0) {
        opts += '<option value="' + escHtml(curVal) + '">' + escHtml(curVal) + '（当前）</option>';
      }
      opts += list.map(m => '<option value="' + escHtml(m) + '">' + escHtml(m) + '</option>').join('');
      opts += '<option value="__CUSTOM__">✏️ 手动输入其他模型...</option>';
      sel.innerHTML = opts;
      sel.value = curVal || list[0];
      inp.value = sel.value;
      apiCache[curApi].model = sel.value;
      inp.style.display = 'none';
      sel.style.display = 'block';
      btn.textContent = '改手动输入';
      btn.style.display = 'inline';
    } else {
      modelUseSelect = false;
      inp.value = curVal;
      inp.style.display = 'block';
      sel.style.display = 'none';
      btn.textContent = '从列表选择 (' + list.length + ')';
      btn.style.display = list.length > 0 ? 'inline' : 'none';
    }
  };
  window.toggleModelInputMode = () => {
    pullCurrentApiInputs();
    renderModelControl(!modelUseSelect);
  };
  window.onModelSelect = () => {
    const sel = document.getElementById('a_model_sel');
    if (sel.value === '__CUSTOM__') {
      renderModelControl(false);
      document.getElementById('a_model').focus();
      return;
    }
    document.getElementById('a_model').value = sel.value;
    apiCache[curApi].model = sel.value;
  };
  const pullCurrentApiInputs = () => {
    apiCache[curApi].name = document.getElementById('a_name').value;
    apiCache[curApi].url  = document.getElementById('a_url').value;
    if (modelUseSelect) {
      const sv = document.getElementById('a_model_sel').value;
      if (sv && sv !== '__CUSTOM__') apiCache[curApi].model = sv;
    } else {
      apiCache[curApi].model = document.getElementById('a_model').value;
    }
    const k = document.getElementById('a_key').value;
    if (k) apiCache[curApi].key = k;
  };
  const pushApiInputs = (idx) => {
    curApi = idx;
    for (let i = 0; i < 3; i++) {
      const b = document.getElementById('ab' + i);
      if (b) {
        b.className = (i === idx) ? 'btn sm active' : 'btn sec sm';
        b.textContent = apiCache[i].name || ('接口 ' + (i + 1));
      }
    }
    document.getElementById('a_name').value = apiCache[idx].name || '';
    document.getElementById('a_url').value  = apiCache[idx].url || '';
    document.getElementById('a_key').value  = '';
    document.getElementById('a_key').placeholder = (apiCache[idx].hasKey || apiCache[idx].key) ? '已保存 Key（留空不修改）' : '请输入 sk-...';
    renderModelControl((apiCache[idx].models || []).length > 0);
  };
  window.switchApiSlot = (idx) => {
    pullCurrentApiInputs();
    pushApiInputs(idx);
  };
  window.setPreset = (i) => {
    highlightPreset(i);
    document.getElementById('prm').value = PRESETS[i];
    window.updatePrmCount();
  };
  window.unlock = async () => {
    sessionPin = document.getElementById('authPin').value;
    document.getElementById('pinCard').style.display = 'none';
    const ok = await loadCfg();
    if (ok) {
      window.loadLogs();
      window.loadHist();
    }
  };
  window.refreshBat = async () => {
    try {
      const r = await fetch('/api/battery');
      const b = await r.json();
      document.getElementById('batStat').textContent = '电池电量：' + b.text;
    } catch (e) { tip('读取电量失败，请确认仍连接在后台热点', false); }
  };
  const loadCfg = async () => {
    try {
      const r = await fetch('/api/config', { headers: headersWithPin() });
      if (r.status === 401) {
        document.getElementById('pinCard').style.display = 'block';
        tip('此设备已设置管理密码，请先解锁', false);
        return false;
      }
      if (!r.ok) {
        tip('加载配置失败：' + (await r.text()), false);
        return false;
      }
      const d = await r.json();
      for (let i = 0; i < 3; i++) {
        document.getElementById('w_s' + i).value = d['w_s' + i] || '';
        document.getElementById('w_p' + i).value = '';
        document.getElementById('w_p' + i).placeholder = d['w_has' + i] ? '已保存（留空不改）' : '输入 Wi-Fi 密码';
      }
      document.getElementById('ap_s').value = d.ap_s || 'Calc-Admin';
      document.getElementById('ap_p').placeholder = d.ap_hasP ? '已保存（留空不改）' : '至少8位';
      if (d.apis && d.apis.length === 3) {
        apiCache = d.apis.map((x, idx) => ({
          name: x.name, url: x.url, hasKey: x.hasKey, key: '', model: x.model,
          models: (apiCache[idx] && apiCache[idx].models) ? apiCache[idx].models : []
        }));
      }
      pushApiInputs(d.a_act || 0);
      ['mtok','tout','slp','dslp','prm','cres','ccol','cont','shrp','ox','oy','bdiv'].forEach(k => {
        if (d[k] !== undefined) document.getElementById(k).value = d[k];
      });
      document.getElementById('utok').checked = !!d.utok;
      window.syncUtokUi();
      document.getElementById('ihd').checked = (d.ihd !== false);
      document.getElementById('cfsh').checked = (d.cfsh !== false);
      document.getElementById('hmir').checked = !!d.hmir;
      document.getElementById('vflp').checked = !!d.vflp;
      document.getElementById('ashk').checked = !!d.ashk;
      document.getElementById('hthk').checked = (d.hthk !== false);
      document.getElementById('ncth').checked = !!d.ncth;
      highlightPreset(d.pidx || 0);
      window.updatePrmCount();
      document.getElementById('batStat').textContent = '电池电量：' + (d.batText || '未接');
      document.getElementById('sysDiag').textContent =
        '固件 ' + (d.fwVer || '') + ' | 上次复位：' + (d.resetReason || '未知') + (d.memText ? (' | ' + d.memText) : '');
      document.getElementById('wifiStat').textContent = d.staIp ? ('已连上路由器/热点: ' + d.staIp) : '当前仅热点模式（保存 Wi-Fi 后双击切 AI 自动联网）';
      return true;
    } catch (e) {
      tip('加载配置失败，请重试', false);
      return false;
    }
  };
  const buildForm = (reboot) => {
    pullCurrentApiInputs();
    const p = new URLSearchParams();
    for (let i = 0; i < 3; i++) {
      p.append('w_s' + i, document.getElementById('w_s' + i).value);
      p.append('w_p' + i, document.getElementById('w_p' + i).value);
      p.append('an' + i, apiCache[i].name || ('接口 ' + (i + 1)));
      p.append('au' + i, apiCache[i].url || '');
      p.append('ak' + i, apiCache[i].key || '');
      p.append('am' + i, apiCache[i].model || '');
    }
    p.append('a_act', String(curApi));
    p.append('ap_s', document.getElementById('ap_s').value);
    p.append('ap_p', document.getElementById('ap_p').value);
    p.append('pin_new', document.getElementById('pin_new').value);
    ['mtok','tout','slp','dslp','prm','cres','ccol','cont','shrp','ox','oy','bdiv'].forEach(k => {
      p.append(k, document.getElementById(k).value);
    });
    p.append('utok', document.getElementById('utok').checked ? '1' : '0');
    p.append('ihd',  document.getElementById('ihd').checked ? '1' : '0');
    p.append('cfsh', document.getElementById('cfsh').checked ? '1' : '0');
    p.append('pidx', String(curPreset));
    p.append('hmir', document.getElementById('hmir').checked ? '1' : '0');
    p.append('vflp', document.getElementById('vflp').checked ? '1' : '0');
    p.append('ashk', document.getElementById('ashk').checked ? '1' : '0');
    p.append('hthk', document.getElementById('hthk').checked ? '1' : '0');
    p.append('ncth', document.getElementById('ncth').checked ? '1' : '0');
    p.append('reboot', reboot ? '1' : '0');
    return p;
  };
  window.save = async (reboot) => {
    if (reboot) stopLiveSnap();
    const apSsid = document.getElementById('ap_s').value.trim();
    const apSsidBytes = new TextEncoder().encode(apSsid).length;
    if (apSsidBytes === 0 || apSsidBytes > 32) {
      tip('后台热点名称长度需在 1~32 字节之间', false);
      return false;
    }
    const apPass = document.getElementById('ap_p').value;
    if (apPass.length > 0 && (apPass.length < 8 || apPass.length > 63)) {
      tip('后台热点密码长度需在 8~63 位之间', false);
      return false;
    }
    if (window.updatePrmCount() > 2000) {
      tip('系统提示词过长（上限 2000 字节），请适当精简', false);
      return false;
    }
    try {
      const r = await fetch('/api/save', { method: 'POST', headers: headersWithPin(), body: buildForm(reboot) });
      const txt = await r.text();
      if (r.status === 401) {
        document.getElementById('pinCard').style.display = 'block';
        tip('管理密码错误或已失效，请先解锁', false);
        return false;
      }
      tip(txt, r.ok);
      if (r.ok) {
        const pn = document.getElementById('pin_new').value;
        if (pn === 'CLEAR') sessionPin = '';
        else if (pn) sessionPin = pn;
        document.getElementById('pin_new').value = '';
        for (let i = 0; i < 3; i++) {
          const wp = document.getElementById('w_p' + i);
          if (wp.value) { wp.value = ''; wp.placeholder = '已保存（留空不改）'; }
          if (apiCache[i].key) { apiCache[i].hasKey = true; apiCache[i].key = ''; }
          const b = document.getElementById('ab' + i);
          if (b) b.textContent = apiCache[i].name || ('接口 ' + (i + 1));
        }
        if (apPass) {
          document.getElementById('ap_p').value = '';
          document.getElementById('ap_p').placeholder = '已保存（留空不改）';
        }
        document.getElementById('a_key').value = '';
        document.getElementById('a_key').placeholder = apiCache[curApi].hasKey ? '已保存 Key（留空不修改）' : '请输入 sk-...';
        return true;
      }
      return false;
    } catch (e) {
      tip('保存失败，请检查热点连接', false);
      return false;
    }
  };
  window.fetchModels = async () => {
    pullCurrentApiInputs();
    const out = document.getElementById('testOut');
    out.textContent = '正在拉取模型列表（请确保已连接有外网的 Wi-Fi）...';
    try {
      const p = new URLSearchParams();
      p.append('slot', String(curApi));
      p.append('url', apiCache[curApi].url || '');
      p.append('key', apiCache[curApi].key || '');
      const r = await fetch('/api/models', { method: 'POST', headers: headersWithPin(), body: p });
      if (r.status === 401) {
        document.getElementById('pinCard').style.display = 'block';
        out.textContent = '请先输入管理密码解锁';
        return;
      }
      if (!r.ok) { out.textContent = '获取失败：' + (await r.text()); return; }
      const list = await r.json();
      apiCache[curApi].models = list;
      renderModelControl(true);
      out.textContent = '拉取成功（共 ' + list.length + ' 个）！已直接填入上方「模型名称」下拉框，选完点保存即可。';
    } catch (e) {
      out.textContent = '请求中断（首次连路由器可能因信道切换使热点短暂断开，请重连热点后再点一次；手机热点请改用路由器/校园Wi-Fi）';
    }
  };
  window.testApi = async () => {
    const out = document.getElementById('testOut');
    out.textContent = '正在保存并测试当前接口，请等待 3~15 秒...';
    try {
      const saved = await window.save(false);
      if (!saved) {
        out.textContent = '配置未保存成功，已取消测试';
        return;
      }
      const r = await fetch('/api/test', { headers: headersWithPin() });
      if (r.status === 401) {
        document.getElementById('pinCard').style.display = 'block';
        out.textContent = '请先输入管理密码解锁';
        return;
      }
      out.textContent = await r.text();
    } catch (e) {
      out.textContent = '请求中断（首次连路由器可能因信道切换使热点短暂断开，重连热点后再点一次即可）';
    }
  };
  window.snap = async () => {
    if (snapBusy) return;
    snapBusy = true;
    const img = document.getElementById('camImg');
    const meta = document.getElementById('snapMeta');
    const q = new URLSearchParams();
    q.set('t', String(Date.now()));
    q.set('cres', document.getElementById('cres').value);
    q.set('ccol', document.getElementById('ccol').value);
    q.set('cfsh', document.getElementById('cfsh').checked ? '1' : '0');
    q.set('hmir', document.getElementById('hmir').checked ? '1' : '0');
    q.set('vflp', document.getElementById('vflp').checked ? '1' : '0');
    q.set('cont', document.getElementById('cont').value);
    q.set('shrp', document.getElementById('shrp').value);
    try {
      const r = await fetch('/api/snap?' + q.toString(), { headers: headersWithPin() });
      if (r.status === 401) {
        stopLiveSnap();
        document.getElementById('pinCard').style.display = 'block';
        tip('此设备已设置管理密码，请先解锁', false);
        return;
      }
      if (!r.ok) {
        stopLiveSnap();
        tip('抓拍预览失败：' + (await r.text()), false);
        return;
      }
      const blob = await r.blob();
      const bytes = Number(r.headers.get('X-Image-Bytes')) || blob.size || 0;
      if (bytes > snapPeakBytes) snapPeakBytes = bytes;
      if (lastSnapUrl) URL.revokeObjectURL(lastSnapUrl);
      lastSnapUrl = URL.createObjectURL(blob);
      img.onload = () => {
        if (meta) {
          const kb = (bytes / 1024).toFixed(1);
          const pk = (snapPeakBytes / 1024).toFixed(1);
          meta.textContent = '分辨率 ' + img.naturalWidth + '×' + img.naturalHeight + ' | 大小 ' + kb + ' KB | 本次最高 ' + pk + ' KB（同画面越大越清晰）';
        }
      };
      img.src = lastSnapUrl;
      img.style.display = 'block';
    } catch (e) {
      stopLiveSnap();
      tip('抓拍预览请求中断，请检查热点连接', false);
    } finally {
      snapBusy = false;
      if (liveSnapActive) {
        liveSnapTimer = setTimeout(() => { if (liveSnapActive) window.snap(); }, 1200);
      }
    }
  };
  window.loadLogs = async () => {
    try {
      const r = await fetch('/api/logs', { headers: headersWithPin() });
      if (r.status === 401) {
        document.getElementById('pinCard').style.display = 'block';
        return;
      }
      if (!r.ok) { tip('读取日志失败：' + (await r.text()), false); return; }
      const list = await r.json();
      document.getElementById('logBox').textContent = list.length ? list.join('\n') : '暂无日志';
    } catch (e) { tip('读取日志失败', false); }
  };
  window.loadHist = async () => {
    try {
      const r = await fetch('/api/history', { headers: headersWithPin() });
      if (r.status === 401) {
        document.getElementById('pinCard').style.display = 'block';
        return;
      }
      if (!r.ok) { tip('读取历史失败：' + (await r.text()), false); return; }
      const list = await r.json();
      const box = document.getElementById('histBox');
      if (!list.length) { box.textContent = '暂无历史记录'; return; }
      box.innerHTML = list.map((x,i) => '<div class="hist"><b>#'+(i+1)+' ('+escHtml(x.t)+')</b>\n'+escHtml(x.a)+'</div>').join('');
    } catch (e) { tip('读取历史失败', false); }
  };
  window.exportCfg = async () => {
    try {
      const r = await fetch('/api/config', { headers: headersWithPin() });
      if (r.status === 401) {
        document.getElementById('pinCard').style.display = 'block';
        tip('此设备已设置管理密码，请先解锁', false);
        return;
      }
      if (!r.ok) { tip('导出失败：' + (await r.text()), false); return; }
      const blob = new Blob([await r.text()], { type: 'application/json' });
      const url = URL.createObjectURL(blob);
      const a = document.createElement('a');
      a.href = url;
      a.download = 'ai_calc_config_backup.json';
      a.click();
      setTimeout(() => URL.revokeObjectURL(url), 1000);
    } catch (e) { tip('导出失败', false); }
  };
  window.importCfg = async (ev) => {
    const f = ev.target.files[0];
    if (!f) return;
    try {
      const d = JSON.parse(await f.text());
      for (let i = 0; i < 3; i++) {
        if (d['w_s' + i] !== undefined) document.getElementById('w_s' + i).value = d['w_s' + i];
      }
      if (d.apis && d.apis.length === 3) {
        apiCache = d.apis.map((x, idx) => {
          const prevHasKey = !!(apiCache[idx] && apiCache[idx].hasKey);
          return { name: x.name || '', url: x.url || '', hasKey: prevHasKey, key: x.key || '', model: x.model || '', models: [] };
        });
        pushApiInputs(d.a_act || 0);
      }
      ['mtok','tout','slp','dslp','prm','cres','ccol','cont','shrp','ox','oy','bdiv'].forEach(k => {
        if (d[k] !== undefined) document.getElementById(k).value = d[k];
      });
      document.getElementById('utok').checked = !!d.utok;
      window.syncUtokUi();
      document.getElementById('ihd').checked = (d.ihd !== false);
      document.getElementById('cfsh').checked = (d.cfsh !== false);
      if (d.ap_s) document.getElementById('ap_s').value = d.ap_s;
      document.getElementById('hmir').checked = !!d.hmir;
      document.getElementById('vflp').checked = !!d.vflp;
      document.getElementById('ashk').checked = !!d.ashk;
      document.getElementById('hthk').checked = (d.hthk !== false);
      document.getElementById('ncth').checked = !!d.ncth;
      if (d.pidx !== undefined) highlightPreset(d.pidx);
      window.updatePrmCount();
      tip('配置已导入表单（不含被脱敏的密码/Key），请点保存生效');
    } catch (e) {
      tip('JSON 文件格式错误', false);
    } finally {
      ev.target.value = '';
    }
  };
  window.uploadOta = () => {
    stopLiveSnap();
    const f = document.getElementById('otaFile').files[0];
    const st = document.getElementById('otaStat');
    if (!f) { st.textContent = '请先选择一个 .bin 固件文件'; return; }
    const fd = new FormData();
    fd.append('firmware', f, f.name);
    const xhr = new XMLHttpRequest();
    xhr.open('POST', '/api/ota', true);
    if (sessionPin) xhr.setRequestHeader('X-Admin-Pin', sessionPin);
    xhr.upload.onprogress = (e) => {
      if (e.lengthComputable) st.textContent = '上传刷写中: ' + Math.round(e.loaded * 100 / e.total) + '%';
    };
    xhr.onload = () => {
      if (xhr.status === 401) document.getElementById('pinCard').style.display = 'block';
      st.textContent = xhr.responseText;
      tip(xhr.responseText, xhr.status === 200);
    };
    xhr.onerror = () => { st.textContent = '上传中断，请检查热点连接'; };
    xhr.send(fd);
  };
  window.factoryReset = async () => {
    stopLiveSnap();
    if (!confirm('确定清空全部 Wi-Fi、API Key 与设置并恢复出厂吗？')) return;
    try {
      const r = await fetch('/api/reset', { method: 'POST', headers: headersWithPin() });
      if (r.status === 401) {
        document.getElementById('pinCard').style.display = 'block';
        tip('管理密码错误，请先解锁', false);
        return;
      }
      tip(await r.text(), r.ok);
    } catch (e) {
      tip('请求中断，请检查热点连接', false);
    }
  };
  (async () => {
    const ok = await loadCfg();
    if (ok) {
      window.loadLogs();
      window.loadHist();
    }
  })();
</script>
</body>
</html>
)rawliteral";

// ==================== 管理密码校验（未设 PIN 时放行） ====================
static bool isAdminAuthorized() {
  bool locked = lockCfg();
  String pin = cfg.adminPin;
  unlockCfg(locked);
  if (pin.length() == 0) return true;
  String supplied = adminServer->hasHeader("X-Admin-Pin") ? adminServer->header("X-Admin-Pin") : adminServer->arg("pin");
  return supplied == pin;
}

static bool checkAdminAuth() {
  if (isAdminAuthorized()) return true;
  adminServer->send(401, "text/plain; charset=utf-8", "管理密码错误");
  return false;
}

// ==================== HTTP 路由实现 ====================
static void handleAdminRoot() {
  touchActivity();
  adminServer->send_P(200, "text/html; charset=utf-8", ADMIN_HTML);
}

static void handleCaptiveRedirect() {
  touchActivity();
  adminServer->sendHeader("Location", String("http://") + WiFi.softAPIP().toString() + "/", true);
  adminServer->send(302, "text/plain", "");
}

static void handleFavicon() {
  adminServer->send(204, "text/plain", "");
}

static void handleApiBattery() {
  touchActivity();
  BatteryStatus b = readBatteryStatus(true);
  String j = "{\"connected\":" + String(b.connected ? "true" : "false") +
             ",\"voltage\":" + String(b.voltage, 2) +
             ",\"percent\":" + String(b.percent) +
             ",\"text\":\"" + jsonEscape(formatBatteryText(b)) + "\"}";
  adminServer->send(200, "application/json; charset=utf-8", j);
}

static void handleApiConfig() {
  touchActivity();
  if (!checkAdminAuth()) return;
  BatteryStatus b = readBatteryStatus();
  String ip = (WiFi.status() == WL_CONNECTED) ? WiFi.localIP().toString() : "";
  adminServer->send(200, "application/json; charset=utf-8", buildConfigJson(false, formatBatteryText(b), ip));
}

static void handleApiSave() {
  touchActivity();
  if (!checkAdminAuth()) return;

  // 先校验热点名、密码与系统提示词长度，避免写入非法参数或撑爆 NVS
  bool hasApSsid = adminServer->hasArg("ap_s");
  String newApSsid;
  if (hasApSsid) {
    newApSsid = adminServer->arg("ap_s");
    newApSsid.trim();
    if (newApSsid.length() == 0 || newApSsid.length() > 32) {
      adminServer->send(400, "text/plain; charset=utf-8", "后台热点名称长度需在 1~32 字节之间");
      return;
    }
  }
  bool hasApPass = adminServer->hasArg("ap_p") && adminServer->arg("ap_p").length() > 0;
  String newApPass;
  if (hasApPass) {
    newApPass = adminServer->arg("ap_p");
    if (newApPass.length() < 8 || newApPass.length() > 63) {
      adminServer->send(400, "text/plain; charset=utf-8", "后台热点密码长度需在 8~63 位之间");
      return;
    }
  }
  if (adminServer->hasArg("prm") && adminServer->arg("prm").length() > 2000) {
    adminServer->send(400, "text/plain; charset=utf-8", "系统提示词过长（上限 2000 字节）");
    return;
  }

  bool wifiChanged = false;
  bool apChanged   = false;
  bool locked = lockCfg();
  for (int i = 0; i < MAX_WIFI_SLOTS; i++) {
    String sk = "w_s" + String(i);
    String pk = "w_p" + String(i);
    if (adminServer->hasArg(sk)) {
      String v = adminServer->arg(sk);
      v.trim();
      if (v != cfg.wifiSsid[i]) wifiChanged = true;
      cfg.wifiSsid[i] = v;
    }
    if (adminServer->hasArg(pk) && adminServer->arg(pk).length() > 0) {
      String vp = adminServer->arg(pk);
      if (vp != cfg.wifiPass[i]) wifiChanged = true;
      cfg.wifiPass[i] = vp;
    }
  }
  if (hasApSsid) {
    if (newApSsid != cfg.apSsid) apChanged = true;
    cfg.apSsid = newApSsid;
  }
  if (hasApPass) {
    if (newApPass != cfg.apPass) apChanged = true;
    cfg.apPass = newApPass;
  }
  if (adminServer->hasArg("pin_new") && adminServer->arg("pin_new").length() > 0) {
    String np = adminServer->arg("pin_new");
    cfg.adminPin = (np == "CLEAR") ? "" : np;
  }
  for (int i = 0; i < MAX_API_SLOTS; i++) {
    String idx = String(i);
    if (adminServer->hasArg("an" + idx)) cfg.apis[i].name  = adminServer->arg("an" + idx);
    if (adminServer->hasArg("au" + idx)) { String v = adminServer->arg("au" + idx); v.trim(); cfg.apis[i].url = v; }
    if (adminServer->hasArg("ak" + idx) && adminServer->arg("ak" + idx).length() > 0) { String v = adminServer->arg("ak" + idx); v.trim(); cfg.apis[i].key = v; }
    if (adminServer->hasArg("am" + idx)) { String v = adminServer->arg("am" + idx); v.trim(); cfg.apis[i].model = v; }
  }
  if (adminServer->hasArg("a_act")) cfg.activeApi       = constrain(adminServer->arg("a_act").toInt(), 0, MAX_API_SLOTS - 1);
  if (adminServer->hasArg("utok"))  cfg.unlimitedTokens = (adminServer->arg("utok") == "1");
  if (adminServer->hasArg("mtok") && adminServer->arg("mtok").length() > 0) {
    cfg.maxTokens = constrain(adminServer->arg("mtok").toInt(), 100, 32000);
  }
  if (adminServer->hasArg("tout"))  cfg.timeoutSec     = constrain(adminServer->arg("tout").toInt(), 10, 120);
  if (adminServer->hasArg("slp"))   cfg.sleepSec       = constrain(adminServer->arg("slp").toInt(), 0, 600);
  if (adminServer->hasArg("dslp"))  cfg.deepSleepMin   = constrain(adminServer->arg("dslp").toInt(), 0, 60);
  if (adminServer->hasArg("ashk"))  cfg.antiShake      = (adminServer->arg("ashk") == "1");
  if (adminServer->hasArg("hthk"))  cfg.hideThink      = (adminServer->arg("hthk") == "1");
  if (adminServer->hasArg("ncth"))  cfg.noCloudThink   = (adminServer->arg("ncth") == "1");
  if (adminServer->hasArg("ihd"))   cfg.imgHighDetail  = (adminServer->arg("ihd") == "1");
  if (adminServer->hasArg("pidx"))  cfg.presetIdx      = constrain(adminServer->arg("pidx").toInt(), 0, 3);
  if (adminServer->hasArg("prm"))   cfg.systemPrompt   = adminServer->arg("prm");
  if (adminServer->hasArg("cres"))  cfg.camRes         = constrain(adminServer->arg("cres").toInt(), 0, 3);
  if (adminServer->hasArg("ccol"))  cfg.camColorMode   = constrain(adminServer->arg("ccol").toInt(), 0, 2);
  if (adminServer->hasArg("cfsh"))  cfg.camFastShutter = (adminServer->arg("cfsh") == "1");
  if (adminServer->hasArg("hmir"))  cfg.hmirror        = (adminServer->arg("hmir") == "1");
  if (adminServer->hasArg("vflp"))  cfg.vflip          = (adminServer->arg("vflp") == "1");
  if (adminServer->hasArg("cont"))  cfg.contrast       = constrain(adminServer->arg("cont").toInt(), -2, 2);
  if (adminServer->hasArg("shrp"))  cfg.sharpness      = constrain(adminServer->arg("shrp").toInt(), -2, 2);
  if (adminServer->hasArg("ox"))    cfg.dispOffsetX    = constrain(adminServer->arg("ox").toInt(), -30, 30);
  if (adminServer->hasArg("oy"))    cfg.dispOffsetY    = constrain(adminServer->arg("oy").toInt(), -30, 30);
  if (adminServer->hasArg("bdiv")) {
    float v = adminServer->arg("bdiv").toFloat();
    if (!isnan(v) && v >= 1.50f && v <= 3.00f) cfg.batDivider = v;
  }
  int activeSlot = cfg.activeApi;
  unlockCfg(locked);

  saveConfig();
  applyCameraParams();
  if (wifiChanged && WiFi.status() == WL_CONNECTED) {
    WiFi.disconnect(false); // 仅断开 STA，保持管理热点不断，以便后续测试/拉取模型切换新 Wi-Fi
  }
  logEvent("已保存配置（当前槽位 #" + String(activeSlot + 1) + "）");

  if (adminServer->hasArg("reboot") && adminServer->arg("reboot") == "1") {
    adminServer->send(200, "text/plain; charset=utf-8", "配置已保存！设备正在重启进入普通计算器模式...");
    delay(600);
    ESP.restart();
  } else {
    String okMsg = "配置已保存到闪存（掉电不丢失）";
    if (apChanged) okMsg += "（热点名/密码将在下次进后台或重启后生效）";
    adminServer->send(200, "text/plain; charset=utf-8", okMsg);
  }
}

static void handleApiModels() {
  touchActivity();
  if (!checkAdminAuth()) return;
  if (WiFi.status() != WL_CONNECTED) {
    connectBestWifi(false, currentJobId);
  }
  if (WiFi.status() != WL_CONNECTED) {
    adminServer->send(502, "text/plain; charset=utf-8", "未连接外网 Wi-Fi，请先填写 Wi-Fi 并点击底部「仅保存配置」");
    return;
  }

  bool locked = lockCfg();
  int defaultSlot = constrain(cfg.activeApi, 0, MAX_API_SLOTS - 1);
  int slot = adminServer->hasArg("slot") ? constrain(adminServer->arg("slot").toInt(), 0, MAX_API_SLOTS - 1) : defaultSlot;
  String fallbackUrl = cfg.apis[slot].url;
  String fallbackKey = cfg.apis[slot].key;
  int timeoutSec     = constrain(cfg.timeoutSec, 10, 120);
  unlockCfg(locked);

  String url = adminServer->hasArg("url") ? adminServer->arg("url") : "";
  String key = adminServer->hasArg("key") ? adminServer->arg("key") : "";
  url.trim();
  key.trim();
  if (url.length() == 0) url = fallbackUrl;
  if (key.length() == 0) key = fallbackKey;

  String modelsJson, err;
  if (fetchModelsFromApi(url, key, timeoutSec, modelsJson, err)) {
    adminServer->send(200, "application/json; charset=utf-8", modelsJson);
  } else {
    adminServer->send(502, "text/plain; charset=utf-8", err);
  }
}

static void handleApiTest() {
  touchActivity();
  if (!checkAdminAuth()) return;
  if (WiFi.status() != WL_CONNECTED) {
    connectBestWifi(false, currentJobId);
  }
  AiJobSnapshot snap = snapshotAiJobConfig();
  String tokParam   = snap.unlimitedTokens ? "" : ",\"max_tokens\":512";
  String thinkParam = snap.noCloudThink ? ",\"enable_thinking\":false" : "";
  String payload =
    String("{\"model\":\"") + jsonEscape(snap.api.model) + "\"" + tokParam + thinkParam +
    ",\"messages\":[{\"role\":\"user\",\"content\":\"回复OK两个字母即可\"}]}";
  String ans, status;
  bool ok = postToAI(snap.api.url, snap.api.key, payload.c_str(), payload.length(), snap.timeoutSec, snap.hideThink, ans, status, false, currentJobId);
  String res = (ok ? "测试通过！ " : "测试失败：") + status + " | 返回: " + ans;
  logEvent(res);
  adminServer->send(200, "text/plain; charset=utf-8", res);
}

static void handleApiSnap() {
  touchActivity();
  if (!checkAdminAuth()) return;
  if (aiBusy || wifiConnecting) {
    adminServer->send(503, "text/plain; charset=utf-8", "摄像头正忙，请等待 1 秒后再点刷新");
    return;
  }

  // 仅用局部变量覆盖预览参数，绝不污染全局 cfg
  CamParamsSnapshot p = snapshotCamParams();
  if (adminServer->hasArg("cres")) p.camRes         = constrain(adminServer->arg("cres").toInt(), 0, 3);
  if (adminServer->hasArg("ccol")) p.camColorMode   = constrain(adminServer->arg("ccol").toInt(), 0, 2);
  if (adminServer->hasArg("cfsh")) p.camFastShutter = (adminServer->arg("cfsh") == "1");
  if (adminServer->hasArg("hmir")) p.hmirror        = (adminServer->arg("hmir") == "1");
  if (adminServer->hasArg("vflp")) p.vflip          = (adminServer->arg("vflp") == "1");
  if (adminServer->hasArg("cont")) p.contrast       = constrain(adminServer->arg("cont").toInt(), -2, 2);
  if (adminServer->hasArg("shrp")) p.sharpness      = constrain(adminServer->arg("shrp").toInt(), -2, 2);

  uint8_t* jpegBuf = nullptr;
  size_t   jpegLen = 0;
  String   err;
  if (!capturePreviewJpegToPsram(p, &jpegBuf, &jpegLen, err)) {
    adminServer->send(500, "text/plain; charset=utf-8", err);
    return;
  }

  adminServer->sendHeader("Cache-Control", "no-store");
  adminServer->sendHeader("X-Image-Bytes", String((unsigned)jpegLen));
  adminServer->setContentLength(jpegLen);
  adminServer->send(200, "image/jpeg", "");
  WiFiClient c = adminServer->client();
  size_t sent = 0;
  while (sent < jpegLen && c.connected()) {
    feedWdtSafe();
    size_t chunk = jpegLen - sent;
    if (chunk > 1024) chunk = 1024;
    size_t w = c.write(jpegBuf + sent, chunk);
    if (w == 0) break;
    sent += w;
    delay(1);
  }
  free(jpegBuf);
}

static void handleApiLogs() {
  touchActivity();
  if (!checkAdminAuth()) return;
  adminServer->send(200, "application/json; charset=utf-8", getLogsJson());
}

static void handleApiHistory() {
  touchActivity();
  if (!checkAdminAuth()) return;
  adminServer->send(200, "application/json; charset=utf-8", getHistoryJson());
}

static void handleApiReset() {
  touchActivity();
  if (!checkAdminAuth()) return;
  factoryResetNVS();
  adminServer->send(200, "text/plain; charset=utf-8", "已清空全部配置，设备正在重启恢复出厂...");
  delay(600);
  ESP.restart();
}

static void handleOtaUpload() {
  touchActivity();
  HTTPUpload& upload = adminServer->upload();
  feedWdtSafe();
  if (upload.status == UPLOAD_FILE_START) {
    if (otaStarted) Update.abort();
    otaStarted  = false;
    otaErrorMsg = "";
    if (!isAdminAuthorized()) {
      otaErrorMsg = "未授权：管理密码错误";
      return;
    }
    abortAiFlag = true;
    currentJobId++;
    int waitMs = 0;
    while ((aiBusy || wifiConnecting) && waitMs < 3000) {
      feedWdtSafe();
      delay(20);
      waitMs += 20;
    }
    if (aiBusy || wifiConnecting) {
      otaErrorMsg = "后台任务仍在退出中，请稍后重试升级";
      return;
    }
    deinitCameraSafe();
    if (!Update.begin(UPDATE_SIZE_UNKNOWN)) {
      otaErrorMsg = "分区不支持 OTA（请将 Partition Scheme 改为 16M Flash 3MB APP）";
      Update.printError(Serial);
    } else {
      otaStarted = true;
    }
  } else if (upload.status == UPLOAD_FILE_WRITE) {
    if (otaStarted && otaErrorMsg.length() == 0 && Update.write(upload.buf, upload.currentSize) != upload.currentSize) {
      otaErrorMsg = "OTA 写入失败";
      Update.printError(Serial);
      Update.abort();
      otaStarted = false;
    }
  } else if (upload.status == UPLOAD_FILE_END) {
    if (otaStarted && otaErrorMsg.length() == 0 && !Update.end(true)) {
      otaErrorMsg = "OTA 校验结束失败";
      Update.printError(Serial);
      Update.abort();
      otaStarted = false;
    }
  } else if (upload.status == UPLOAD_FILE_ABORTED) {
    if (otaStarted) Update.abort();
    otaStarted  = false;
    otaErrorMsg = "固件上传被中途打断，请重新上传";
  }
}

static void handleOtaFinish() {
  if (!checkAdminAuth()) {
    if (otaStarted) Update.abort();
    otaStarted  = false;
    otaErrorMsg = "";
    return;
  }
  if (!otaStarted) {
    if (otaErrorMsg.length() > 0) {
      String err = otaErrorMsg;
      otaErrorMsg = "";
      adminServer->send(500, "text/plain; charset=utf-8", err);
    } else {
      adminServer->send(400, "text/plain; charset=utf-8", "未收到有效固件文件");
    }
    return;
  }
  if (otaErrorMsg.length() == 0 && !Update.hasError() && Update.isFinished()) {
    otaStarted = false;
    adminServer->send(200, "text/plain; charset=utf-8", "固件升级成功！设备正在自动重启...");
    delay(600);
    ESP.restart();
  } else {
    Update.abort();
    otaStarted = false;
    String err = otaErrorMsg.length() > 0 ? otaErrorMsg : "OTA 失败，请检查分区表设置";
    otaErrorMsg = "";
    adminServer->send(500, "text/plain; charset=utf-8", err);
  }
}

static void stopAdminServer() {
  dnsServer.stop();
  if (adminServer != nullptr) {
    adminServer->stop();
    delete adminServer;
    adminServer = nullptr;
  }
  serverRunning = false;
}

static void startAdminServer() {
  // 关键修复：先彻底清理旧服务实例，并等 Core0 旧任务退出，防止二次进入后台卡死
  stopAdminServer();
  int waitMs = 0;
  while ((wifiConnecting || aiBusy) && waitMs < 1500) {
    feedWdtSafe();
    delay(20);
    waitMs += 20;
  }

  WiFi.persistent(false);
  WiFi.disconnect(false);
  WiFi.mode(WIFI_AP_STA);
  delay(150);
  feedWdtSafe();

  bool locked = lockCfg();
  String apSsid = cfg.apSsid;
  String apPass = cfg.apPass;
  unlockCfg(locked);

  IPAddress apIp(192, 168, 4, 1);
  IPAddress apMask(255, 255, 255, 0);
  WiFi.softAPConfig(apIp, apIp, apMask);
  WiFi.softAP(apSsid.c_str(), apPass.c_str());
  delay(150);
  feedWdtSafe();

  // Captive Portal：手机连上热点后所有域名解析到 192.168.4.1，自动弹出配置页面
  dnsServer.start(53, "*", apIp);

  // 每次进入后台都新建干净的 WebServer 实例，彻底杜绝二次进后台端口假死
  adminServer = new WebServer(80);
  const char* hdrKeys[] = { "X-Admin-Pin" };
  adminServer->collectHeaders(hdrKeys, 1);

  adminServer->on("/",            HTTP_GET,  handleAdminRoot);
  adminServer->on("/favicon.ico", HTTP_GET,  handleFavicon);
  adminServer->on("/api/battery", HTTP_GET,  handleApiBattery);
  adminServer->on("/api/config",  HTTP_GET,  handleApiConfig);
  adminServer->on("/api/save",    HTTP_POST, handleApiSave);
  adminServer->on("/api/models",  HTTP_POST, handleApiModels);
  adminServer->on("/api/test",    HTTP_GET,  handleApiTest);
  adminServer->on("/api/snap",    HTTP_GET,  handleApiSnap);
  adminServer->on("/api/logs",    HTTP_GET,  handleApiLogs);
  adminServer->on("/api/history", HTTP_GET,  handleApiHistory);
  adminServer->on("/api/reset",   HTTP_POST, handleApiReset);
  adminServer->on("/api/ota",     HTTP_POST, handleOtaFinish, handleOtaUpload);
  adminServer->onNotFound(handleCaptiveRedirect);
  adminServer->begin();
  serverRunning = true;
}

static void serviceAdminServer() {
  if (!serverRunning || adminServer == nullptr) return;
  dnsServer.processNextRequest();
  adminServer->handleClient();
}
