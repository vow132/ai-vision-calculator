#pragma once
#include <Arduino.h>
#include <Preferences.h>
#include <esp_system.h>
#include "config.h"

static Preferences prefs;
static HistoryItem historyBuf[MAX_HISTORY];
static int         historyCount = 0;

static String      logBuf[MAX_LOG_LINES];
static int         logHead      = 0;
static int         logCount     = 0;

// ==================== 系统诊断信息（复位原因与内存余量） ====================
static String getResetReasonText() {
  switch (esp_reset_reason()) {
    case ESP_RST_POWERON:   return "正常上电";
    case ESP_RST_SW:        return "软件重启";
    case ESP_RST_PANIC:     return "异常崩溃(Panic)";
    case ESP_RST_INT_WDT:   return "中断看门狗复位";
    case ESP_RST_TASK_WDT:  return "任务看门狗复位";
    case ESP_RST_WDT:       return "硬件看门狗复位";
    case ESP_RST_DEEPSLEEP: return "深度休眠唤醒";
    case ESP_RST_BROWNOUT:  return "电池欠压(Brownout)";
    default:                return "其他复位";
  }
}

static String getMemoryDiagText() {
  uint32_t freeRam   = ESP.getFreeHeap() / 1024U;
  uint32_t freePsram = ESP.getFreePsram() / 1024U;
  return "RAM " + String((unsigned)freeRam) + "KB | PSRAM " + String((unsigned)freePsram) + "KB";
}

// ==================== UTF-8 墨水屏自动换行与分页工具（中英混排不截断半个汉字） ====================
static int paginateUtf8Text(const String& text, int maxColsPerLine, int maxLinesPerPage,
                            String* outPages, int maxPages) {
  if (!outPages || maxColsPerLine < 2 || maxLinesPerPage < 1 || maxPages < 1 || text.length() == 0) {
    return 0;
  }

  int pageIdx = -1;
  int lineInPage = 0;
  int col = 0;
  bool needNewPage = true;
  size_t len = text.length();
  size_t i = 0;

  while (i < len) {
    unsigned char b = (unsigned char)text[i];
    if (b == '\r') {
      i++;
      continue;
    }

    if (b == '\n') {
      i++;
      if (needNewPage) continue;
      lineInPage++;
      col = 0;
      if (lineInPage >= maxLinesPerPage) {
        needNewPage = true;
      } else {
        outPages[pageIdx] += '\n';
      }
      continue;
    }

    size_t charBytes = 1;
    int charWidth = 1;
    if ((b & 0x80) == 0x00) {
      charBytes = 1;
      charWidth = 1;
    } else if ((b & 0xE0) == 0xC0) {
      charBytes = (i + 2 <= len) ? 2 : (len - i);
      charWidth = 1;
    } else if ((b & 0xF0) == 0xE0) {
      charBytes = (i + 3 <= len) ? 3 : (len - i);
      charWidth = 2; // CJK 汉字与全角标点按 2 列宽计
    } else if ((b & 0xF8) == 0xF0) {
      charBytes = (i + 4 <= len) ? 4 : (len - i);
      charWidth = 2;
    }

    if (needNewPage) {
      if (pageIdx + 1 >= maxPages) break;
      pageIdx++;
      outPages[pageIdx] = "";
      lineInPage = 0;
      col = 0;
      needNewPage = false;
    }

    if (col + charWidth > maxColsPerLine && col > 0) {
      lineInPage++;
      col = 0;
      if (lineInPage >= maxLinesPerPage) {
        if (pageIdx + 1 >= maxPages) break;
        pageIdx++;
        outPages[pageIdx] = "";
        lineInPage = 0;
      } else {
        outPages[pageIdx] += '\n';
      }
    }

    for (size_t k = 0; k < charBytes; k++) {
      outPages[pageIdx] += text[i + k];
    }
    col += charWidth;
    i += charBytes;
  }

  return (pageIdx >= 0) ? (pageIdx + 1) : 0;
}

// ==================== JSON 转义与脱敏 ====================
static String jsonEscape(const String& s) {
  String out;
  out.reserve(s.length() + 16);
  for (size_t i = 0; i < s.length(); i++) {
    char c = s[i];
    if (c == '"')       out += "\\\"";
    else if (c == '\\') out += "\\\\";
    else if (c == '\n') out += "\\n";
    else if (c == '\r') out += "\\r";
    else if (c == '\t') out += "\\t";
    else if ((unsigned char)c >= 0x20) out += c;
  }
  return out;
}

// ==================== 环形运行日志（免插线网页排错） ====================
static void logEvent(const String& msg) {
  String line = "[" + String(millis() / 1000) + "s] " + msg;
  Serial.println(line);
  if (logMutex && xSemaphoreTake(logMutex, pdMS_TO_TICKS(100)) == pdTRUE) {
    logBuf[logHead] = line;
    logHead = (logHead + 1) % MAX_LOG_LINES;
    if (logCount < MAX_LOG_LINES) logCount++;
    xSemaphoreGive(logMutex);
  }
}

static String getLogsJson() {
  String j = "[";
  if (logMutex && xSemaphoreTake(logMutex, pdMS_TO_TICKS(150)) == pdTRUE) {
    int start = (logCount < MAX_LOG_LINES) ? 0 : logHead;
    for (int i = 0; i < logCount; i++) {
      int idx = (start + i) % MAX_LOG_LINES;
      if (i > 0) j += ",";
      j += "\"" + jsonEscape(logBuf[idx]) + "\"";
    }
    xSemaphoreGive(logMutex);
  }
  j += "]";
  return j;
}

// ==================== 历史记录（互斥锁跨核保护） ====================
static void pushHistory(const String& ans) {
  if (histMutex && xSemaphoreTake(histMutex, pdMS_TO_TICKS(200)) == pdTRUE) {
    for (int i = MAX_HISTORY - 1; i > 0; i--) {
      historyBuf[i] = historyBuf[i - 1];
    }
    historyBuf[0].timeTag = String("开机后 ") + String(millis() / 1000) + "s";
    historyBuf[0].answer  = ans;
    if (historyCount < MAX_HISTORY) historyCount++;
    xSemaphoreGive(histMutex);
  }
}

static String getHistoryJson() {
  String j = "[";
  if (histMutex && xSemaphoreTake(histMutex, pdMS_TO_TICKS(200)) == pdTRUE) {
    for (int i = 0; i < historyCount; i++) {
      if (i > 0) j += ",";
      j += "{\"t\":\"" + jsonEscape(historyBuf[i].timeTag) + "\",\"a\":\"" + jsonEscape(historyBuf[i].answer) + "\"}";
    }
    xSemaphoreGive(histMutex);
  }
  j += "]";
  return j;
}

// ==================== 跨核配置快照（严守非递归锁，持锁内不得再调加锁函数） ====================
static inline bool lockCfg(TickType_t ticks = pdMS_TO_TICKS(500)) {
  if (!cfgMutex) return false;
  return xSemaphoreTake(cfgMutex, ticks) == pdTRUE;
}

static inline void unlockCfg(bool locked) {
  if (locked && cfgMutex) xSemaphoreGive(cfgMutex);
}

static AiJobSnapshot snapshotAiJobConfig() {
  AiJobSnapshot snap;
  bool locked = lockCfg();
  int idx = constrain(cfg.activeApi, 0, MAX_API_SLOTS - 1);
  snap.api             = cfg.apis[idx];
  snap.maxTokens       = cfg.maxTokens;
  snap.unlimitedTokens = cfg.unlimitedTokens;
  snap.timeoutSec      = constrain(cfg.timeoutSec, 10, 120);
  snap.antiShake       = cfg.antiShake;
  snap.hideThink       = cfg.hideThink;
  snap.noCloudThink    = cfg.noCloudThink;
  snap.imgHighDetail   = cfg.imgHighDetail;
  snap.systemPrompt    = cfg.systemPrompt;
  unlockCfg(locked);
  return snap;
}

static void snapshotWifiCreds(String ssids[MAX_WIFI_SLOTS], String passes[MAX_WIFI_SLOTS]) {
  bool locked = lockCfg();
  for (int i = 0; i < MAX_WIFI_SLOTS; i++) {
    ssids[i]  = cfg.wifiSsid[i];
    passes[i] = cfg.wifiPass[i];
  }
  unlockCfg(locked);
}

static CamParamsSnapshot snapshotCamParams() {
  CamParamsSnapshot snap;
  bool locked = lockCfg();
  snap.camRes         = constrain(cfg.camRes, 0, 3);
  snap.camColorMode   = constrain(cfg.camColorMode, 0, 2);
  snap.camFastShutter = cfg.camFastShutter;
  snap.hmirror        = cfg.hmirror;
  snap.vflip          = cfg.vflip;
  snap.contrast       = constrain(cfg.contrast, -2, 2);
  snap.sharpness      = constrain(cfg.sharpness, -2, 2);
  unlockCfg(locked);
  return snap;
}

static float snapshotBatDivider() {
  bool locked = lockCfg();
  float val = cfg.batDivider;
  unlockCfg(locked);
  if (isnan(val) || val < 1.50f || val > 3.00f) return 2.00f;
  return val;
}

static int snapshotSleepSec() {
  bool locked = lockCfg();
  int val = constrain(cfg.sleepSec, 0, 600);
  unlockCfg(locked);
  return val;
}

static int snapshotDeepSleepMin() {
  bool locked = lockCfg();
  int val = constrain(cfg.deepSleepMin, 0, 60);
  unlockCfg(locked);
  return val;
}

// ==================== NVS 掉电保存读写与恢复出厂 ====================
static void loadConfig() {
  bool locked = lockCfg();
  prefs.begin("aicalc", true);
  for (int i = 0; i < MAX_WIFI_SLOTS; i++) {
    cfg.wifiSsid[i] = prefs.getString(("w_s" + String(i)).c_str(), "");
    cfg.wifiPass[i] = prefs.getString(("w_p" + String(i)).c_str(), "");
  }
  cfg.apSsid = prefs.getString("ap_s", "Calc-Admin");
  if (cfg.apSsid.length() == 0 || cfg.apSsid.length() > 32) cfg.apSsid = "Calc-Admin";
  cfg.apPass = prefs.getString("ap_p", "12345678");
  if (cfg.apPass.length() < 8 || cfg.apPass.length() > 63) cfg.apPass = "12345678";
  cfg.adminPin = prefs.getString("pin", "");

  cfg.activeApi = constrain(prefs.getInt("a_act", 0), 0, MAX_API_SLOTS - 1);
  // 兼容旧版单 API 字段迁移
  String legacyUrl = prefs.getString("url", "https://api.openai.com/v1/chat/completions");
  String legacyKey = prefs.getString("key", "");
  String legacyMod = prefs.getString("mod", "gpt-4o");

  for (int i = 0; i < MAX_API_SLOTS; i++) {
    String idx = String(i);
    cfg.apis[i].name  = prefs.getString(("an" + idx).c_str(), String("接口 ") + String(i + 1));
    cfg.apis[i].url   = prefs.getString(("au" + idx).c_str(), i == 0 ? legacyUrl : "");
    cfg.apis[i].key   = prefs.getString(("ak" + idx).c_str(), i == 0 ? legacyKey : "");
    cfg.apis[i].model = prefs.getString(("am" + idx).c_str(), i == 0 ? legacyMod : "");
  }

  cfg.maxTokens       = constrain(prefs.getInt("mtok", 2000), 100, 32000);
  cfg.unlimitedTokens = prefs.getBool("utok", false);
  cfg.timeoutSec      = constrain(prefs.getInt("tout", 60), 10, 120);
  cfg.sleepSec        = constrain(prefs.getInt("slp",  90), 0, 600);
  cfg.deepSleepMin    = constrain(prefs.getInt("dslp", 0), 0, 60);
  cfg.antiShake       = prefs.getBool("ashk", true);
  cfg.hideThink       = prefs.getBool("hthk", true);
  cfg.noCloudThink    = prefs.getBool("ncth", false);
  cfg.imgHighDetail   = prefs.getBool("ihd",  true);
  cfg.presetIdx       = constrain(prefs.getInt("pidx", 0), 0, 3);
  cfg.systemPrompt    = prefs.getString("prm", PRESET_PROMPTS[0]);
  cfg.camRes          = constrain(prefs.getInt("cres", 2), 0, 3);   // 新刷机默认 UXGA 1600x1200（兼容旧 NVS）
  cfg.camColorMode    = constrain(prefs.getInt("ccol", 1), 0, 2);   // 默认低饱和试卷模式
  cfg.camFastShutter  = prefs.getBool("cfsh", true);                // 默认暗光优先快门防糊
  cfg.hmirror         = prefs.getBool("hmir", true);
  cfg.vflip           = prefs.getBool("vflp", false);
  cfg.contrast        = constrain(prefs.getInt("cont", 1), -2, 2);
  cfg.sharpness       = constrain(prefs.getInt("shrp", 2), -2, 2);
  cfg.dispOffsetX     = constrain(prefs.getInt("ox", 0), -30, 30);
  cfg.dispOffsetY     = constrain(prefs.getInt("oy", 0), -30, 30);
  cfg.batDivider      = prefs.getFloat("bdiv", 2.00f);
  if (isnan(cfg.batDivider) || cfg.batDivider < 1.50f || cfg.batDivider > 3.00f) cfg.batDivider = 2.00f;
  prefs.end();
  unlockCfg(locked);
}

static void saveConfig() {
  bool locked = lockCfg();
  AppConfig snap = cfg;
  unlockCfg(locked);

  prefs.begin("aicalc", false);
  for (int i = 0; i < MAX_WIFI_SLOTS; i++) {
    prefs.putString(("w_s" + String(i)).c_str(), snap.wifiSsid[i]);
    prefs.putString(("w_p" + String(i)).c_str(), snap.wifiPass[i]);
  }
  prefs.putString("ap_s", snap.apSsid);
  prefs.putString("ap_p", snap.apPass);
  prefs.putString("pin",  snap.adminPin);
  prefs.putInt("a_act",   constrain(snap.activeApi, 0, MAX_API_SLOTS - 1));
  for (int i = 0; i < MAX_API_SLOTS; i++) {
    String idx = String(i);
    prefs.putString(("an" + idx).c_str(), snap.apis[i].name);
    prefs.putString(("au" + idx).c_str(), snap.apis[i].url);
    prefs.putString(("ak" + idx).c_str(), snap.apis[i].key);
    prefs.putString(("am" + idx).c_str(), snap.apis[i].model);
  }
  prefs.putInt("mtok",    constrain(snap.maxTokens, 100, 32000));
  prefs.putBool("utok",   snap.unlimitedTokens);
  prefs.putInt("tout",    constrain(snap.timeoutSec, 10, 120));
  prefs.putInt("slp",     constrain(snap.sleepSec, 0, 600));
  prefs.putInt("dslp",    constrain(snap.deepSleepMin, 0, 60));
  prefs.putBool("ashk",   snap.antiShake);
  prefs.putBool("hthk",   snap.hideThink);
  prefs.putBool("ncth",   snap.noCloudThink);
  prefs.putBool("ihd",    snap.imgHighDetail);
  prefs.putInt("pidx",    constrain(snap.presetIdx, 0, 3));
  prefs.putString("prm",  snap.systemPrompt);
  prefs.putInt("cres",    constrain(snap.camRes, 0, 3));
  prefs.putInt("ccol",    constrain(snap.camColorMode, 0, 2));
  prefs.putBool("cfsh",   snap.camFastShutter);
  prefs.putBool("hmir",   snap.hmirror);
  prefs.putBool("vflp",   snap.vflip);
  prefs.putInt("cont",    constrain(snap.contrast, -2, 2));
  prefs.putInt("shrp",    constrain(snap.sharpness, -2, 2));
  prefs.putInt("ox",      constrain(snap.dispOffsetX, -30, 30));
  prefs.putInt("oy",      constrain(snap.dispOffsetY, -30, 30));
  prefs.putFloat("bdiv",  snap.batDivider);
  prefs.end();
}

static void factoryResetNVS() {
  prefs.begin("aicalc", false);
  prefs.clear();
  prefs.end();
  logEvent("已清空 NVS 配置，恢复出厂设置");
}

// 导出不含明文密码/Key 的配置快照，也可用于备份恢复
static String buildConfigJson(bool includeSecrets, const String& batText, const String& staIp) {
  bool locked = lockCfg();
  AppConfig snap = cfg;
  unlockCfg(locked);

  String j = "{";
  for (int i = 0; i < MAX_WIFI_SLOTS; i++) {
    j += "\"w_s" + String(i) + "\":\"" + jsonEscape(snap.wifiSsid[i]) + "\",";
    j += "\"w_has" + String(i) + "\":" + String(snap.wifiPass[i].length() > 0 ? "true" : "false") + ",";
    if (includeSecrets) {
      j += "\"w_p" + String(i) + "\":\"" + jsonEscape(snap.wifiPass[i]) + "\",";
    }
  }
  j += "\"ap_s\":\"" + jsonEscape(snap.apSsid) + "\",";
  j += "\"ap_hasP\":" + String(snap.apPass.length() > 0 ? "true" : "false") + ",";
  if (includeSecrets) {
    j += "\"ap_p\":\"" + jsonEscape(snap.apPass) + "\",";
  }
  j += "\"hasPin\":" + String(snap.adminPin.length() > 0 ? "true" : "false") + ",";
  j += "\"a_act\":" + String(snap.activeApi) + ",\"apis\":[";
  for (int i = 0; i < MAX_API_SLOTS; i++) {
    if (i > 0) j += ",";
    j += "{\"name\":\"" + jsonEscape(snap.apis[i].name) + "\",";
    j += "\"url\":\"" + jsonEscape(snap.apis[i].url) + "\",";
    j += "\"hasKey\":" + String(snap.apis[i].key.length() > 0 ? "true" : "false") + ",";
    if (includeSecrets) {
      j += "\"key\":\"" + jsonEscape(snap.apis[i].key) + "\",";
    }
    j += "\"model\":\"" + jsonEscape(snap.apis[i].model) + "\"}";
  }
  j += "],";
  j += "\"mtok\":" + String(snap.maxTokens) + ",";
  j += "\"utok\":" + String(snap.unlimitedTokens ? "true" : "false") + ",";
  j += "\"tout\":" + String(snap.timeoutSec) + ",";
  j += "\"slp\":"  + String(snap.sleepSec) + ",";
  j += "\"dslp\":" + String(snap.deepSleepMin) + ",";
  j += "\"ashk\":" + String(snap.antiShake ? "true" : "false") + ",";
  j += "\"hthk\":" + String(snap.hideThink ? "true" : "false") + ",";
  j += "\"ncth\":" + String(snap.noCloudThink ? "true" : "false") + ",";
  j += "\"ihd\":"  + String(snap.imgHighDetail ? "true" : "false") + ",";
  j += "\"pidx\":" + String(snap.presetIdx) + ",";
  j += "\"prm\":\"" + jsonEscape(snap.systemPrompt) + "\",";
  j += "\"cres\":" + String(snap.camRes) + ",";
  j += "\"ccol\":" + String(snap.camColorMode) + ",";
  j += "\"cfsh\":" + String(snap.camFastShutter ? "true" : "false") + ",";
  j += "\"hmir\":" + String(snap.hmirror ? "true" : "false") + ",";
  j += "\"vflp\":" + String(snap.vflip ? "true" : "false") + ",";
  j += "\"cont\":" + String(snap.contrast) + ",";
  j += "\"shrp\":" + String(snap.sharpness) + ",";
  j += "\"ox\":"   + String(snap.dispOffsetX) + ",";
  j += "\"oy\":"   + String(snap.dispOffsetY) + ",";
  j += "\"bdiv\":" + String(snap.batDivider, 2) + ",";
  j += "\"fwVer\":\"" + jsonEscape(FW_VERSION) + "\",";
  j += "\"resetReason\":\"" + jsonEscape(getResetReasonText()) + "\",";
  j += "\"memText\":\"" + jsonEscape(getMemoryDiagText()) + "\",";
  j += "\"batText\":\"" + jsonEscape(batText) + "\",";
  j += "\"staIp\":\"" + jsonEscape(staIp) + "\"";
  j += "}";
  return j;
}
