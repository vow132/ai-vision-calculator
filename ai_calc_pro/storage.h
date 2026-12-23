#pragma once
#include <Arduino.h>
#include <Preferences.h>
#include "config.h"

static Preferences prefs;
static HistoryItem historyBuf[MAX_HISTORY];
static int         historyCount = 0;

static String      logBuf[MAX_LOG_LINES];
static int         logHead      = 0;
static int         logCount     = 0;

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

// ==================== NVS 掉电保存读写与恢复出厂 ====================
static void loadConfig() {
  prefs.begin("aicalc", true);
  for (int i = 0; i < MAX_WIFI_SLOTS; i++) {
    cfg.wifiSsid[i] = prefs.getString(("w_s" + String(i)).c_str(), "");
    cfg.wifiPass[i] = prefs.getString(("w_p" + String(i)).c_str(), "");
  }
  cfg.apSsid   = prefs.getString("ap_s", "Calc-Admin");
  cfg.apPass   = prefs.getString("ap_p", "12345678");
  if (cfg.apPass.length() < 8) cfg.apPass = "12345678";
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

  cfg.maxTokens       = prefs.getInt("mtok", 2000);
  cfg.unlimitedTokens = prefs.getBool("utok", false);
  cfg.timeoutSec      = prefs.getInt("tout", 60);
  cfg.sleepSec        = prefs.getInt("slp",  90);
  cfg.antiShake       = prefs.getBool("ashk", true);
  cfg.hideThink       = prefs.getBool("hthk", true);
  cfg.noCloudThink    = prefs.getBool("ncth", false);
  cfg.presetIdx       = constrain(prefs.getInt("pidx", 0), 0, 3);
  cfg.systemPrompt    = prefs.getString("prm", PRESET_PROMPTS[0]);
  cfg.camRes          = constrain(prefs.getInt("cres", 0), 0, 3);
  cfg.hmirror         = prefs.getBool("hmir", true);
  cfg.vflip           = prefs.getBool("vflp", false);
  cfg.contrast        = prefs.getInt("cont", 1);
  cfg.sharpness       = prefs.getInt("shrp", 2);
  cfg.dispOffsetX     = prefs.getInt("ox", 0);
  cfg.dispOffsetY     = prefs.getInt("oy", 0);
  cfg.batDivider      = prefs.getFloat("bdiv", 2.00f);
  if (isnan(cfg.batDivider) || cfg.batDivider < 1.50f || cfg.batDivider > 3.00f) cfg.batDivider = 2.00f;
  prefs.end();
}

static void saveConfig() {
  prefs.begin("aicalc", false);
  for (int i = 0; i < MAX_WIFI_SLOTS; i++) {
    prefs.putString(("w_s" + String(i)).c_str(), cfg.wifiSsid[i]);
    prefs.putString(("w_p" + String(i)).c_str(), cfg.wifiPass[i]);
  }
  prefs.putString("ap_s", cfg.apSsid);
  prefs.putString("ap_p", cfg.apPass);
  prefs.putString("pin",  cfg.adminPin);
  prefs.putInt("a_act",   constrain(cfg.activeApi, 0, MAX_API_SLOTS - 1));
  for (int i = 0; i < MAX_API_SLOTS; i++) {
    String idx = String(i);
    prefs.putString(("an" + idx).c_str(), cfg.apis[i].name);
    prefs.putString(("au" + idx).c_str(), cfg.apis[i].url);
    prefs.putString(("ak" + idx).c_str(), cfg.apis[i].key);
    prefs.putString(("am" + idx).c_str(), cfg.apis[i].model);
  }
  prefs.putInt("mtok",    cfg.maxTokens);
  prefs.putBool("utok",   cfg.unlimitedTokens);
  prefs.putInt("tout",    cfg.timeoutSec);
  prefs.putInt("slp",     cfg.sleepSec);
  prefs.putBool("ashk",   cfg.antiShake);
  prefs.putBool("hthk",   cfg.hideThink);
  prefs.putBool("ncth",   cfg.noCloudThink);
  prefs.putInt("pidx",    cfg.presetIdx);
  prefs.putString("prm",  cfg.systemPrompt);
  prefs.putInt("cres",    constrain(cfg.camRes, 0, 3));
  prefs.putBool("hmir",   cfg.hmirror);
  prefs.putBool("vflp",   cfg.vflip);
  prefs.putInt("cont",    cfg.contrast);
  prefs.putInt("shrp",    cfg.sharpness);
  prefs.putInt("ox",      cfg.dispOffsetX);
  prefs.putInt("oy",      cfg.dispOffsetY);
  prefs.putFloat("bdiv",  cfg.batDivider);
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
  String j = "{";
  for (int i = 0; i < MAX_WIFI_SLOTS; i++) {
    j += "\"w_s" + String(i) + "\":\"" + jsonEscape(cfg.wifiSsid[i]) + "\",";
    j += "\"w_has" + String(i) + "\":" + String(cfg.wifiPass[i].length() > 0 ? "true" : "false") + ",";
    if (includeSecrets) {
      j += "\"w_p" + String(i) + "\":\"" + jsonEscape(cfg.wifiPass[i]) + "\",";
    }
  }
  j += "\"ap_s\":\"" + jsonEscape(cfg.apSsid) + "\",";
  j += "\"ap_hasP\":" + String(cfg.apPass.length() > 0 ? "true" : "false") + ",";
  if (includeSecrets) {
    j += "\"ap_p\":\"" + jsonEscape(cfg.apPass) + "\",";
  }
  j += "\"hasPin\":" + String(cfg.adminPin.length() > 0 ? "true" : "false") + ",";
  j += "\"a_act\":" + String(cfg.activeApi) + ",\"apis\":[";
  for (int i = 0; i < MAX_API_SLOTS; i++) {
    if (i > 0) j += ",";
    j += "{\"name\":\"" + jsonEscape(cfg.apis[i].name) + "\",";
    j += "\"url\":\"" + jsonEscape(cfg.apis[i].url) + "\",";
    j += "\"hasKey\":" + String(cfg.apis[i].key.length() > 0 ? "true" : "false") + ",";
    if (includeSecrets) {
      j += "\"key\":\"" + jsonEscape(cfg.apis[i].key) + "\",";
    }
    j += "\"model\":\"" + jsonEscape(cfg.apis[i].model) + "\"}";
  }
  j += "],";
  j += "\"mtok\":" + String(cfg.maxTokens) + ",";
  j += "\"utok\":" + String(cfg.unlimitedTokens ? "true" : "false") + ",";
  j += "\"tout\":" + String(cfg.timeoutSec) + ",";
  j += "\"slp\":"  + String(cfg.sleepSec) + ",";
  j += "\"ashk\":" + String(cfg.antiShake ? "true" : "false") + ",";
  j += "\"hthk\":" + String(cfg.hideThink ? "true" : "false") + ",";
  j += "\"ncth\":" + String(cfg.noCloudThink ? "true" : "false") + ",";
  j += "\"pidx\":" + String(cfg.presetIdx) + ",";
  j += "\"prm\":\"" + jsonEscape(cfg.systemPrompt) + "\",";
  j += "\"cres\":" + String(cfg.camRes) + ",";
  j += "\"hmir\":" + String(cfg.hmirror ? "true" : "false") + ",";
  j += "\"vflp\":" + String(cfg.vflip ? "true" : "false") + ",";
  j += "\"cont\":" + String(cfg.contrast) + ",";
  j += "\"shrp\":" + String(cfg.sharpness) + ",";
  j += "\"ox\":"   + String(cfg.dispOffsetX) + ",";
  j += "\"oy\":"   + String(cfg.dispOffsetY) + ",";
  j += "\"bdiv\":" + String(cfg.batDivider, 2) + ",";
  j += "\"batText\":\"" + jsonEscape(batText) + "\",";
  j += "\"staIp\":\"" + jsonEscape(staIp) + "\"";
  j += "}";
  return j;
}
