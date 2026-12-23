#pragma once
#include <Arduino.h>
#include <WiFi.h>
#include <WiFiClient.h>
#include <WiFiClientSecure.h>
#include "config.h"
#include "storage.h"
#include "camera_hal.h"

static const char b64_table[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

// ==================== 编码与解析工具 ====================
static size_t base64Encode(const uint8_t* src, size_t len, char* out) {
  size_t i = 0, j = 0;
  while (i < len) {
    uint32_t a = i < len ? src[i++] : 0;
    uint32_t b = i < len ? src[i++] : 0;
    uint32_t c = i < len ? src[i++] : 0;
    uint32_t triple = (a << 16) | (b << 8) | c;
    out[j++] = b64_table[(triple >> 18) & 0x3F];
    out[j++] = b64_table[(triple >> 12) & 0x3F];
    out[j++] = b64_table[(triple >> 6) & 0x3F];
    out[j++] = b64_table[triple & 0x3F];
  }
  int mod = len % 3;
  if (mod == 1) { out[j - 2] = '='; out[j - 1] = '='; }
  else if (mod == 2) { out[j - 1] = '='; }
  out[j] = '\0';
  return j;
}

static int hexVal(char c) {
  if (c >= '0' && c <= '9') return c - '0';
  if (c >= 'a' && c <= 'f') return 10 + (c - 'a');
  if (c >= 'A' && c <= 'F') return 10 + (c - 'A');
  return -1;
}

static void appendUtf8(String& out, uint32_t cp) {
  if (cp < 0x80) {
    out += (char)cp;
  } else if (cp < 0x800) {
    out += (char)(0xC0 | (cp >> 6));
    out += (char)(0x80 | (cp & 0x3F));
  } else if (cp < 0x10000) {
    out += (char)(0xE0 | (cp >> 12));
    out += (char)(0x80 | ((cp >> 6) & 0x3F));
    out += (char)(0x80 | (cp & 0x3F));
  } else {
    out += (char)(0xF0 | (cp >> 18));
    out += (char)(0x80 | ((cp >> 12) & 0x3F));
    out += (char)(0x80 | ((cp >> 6) & 0x3F));
    out += (char)(0x80 | (cp & 0x3F));
  }
}

static String decodeChunkedBody(const String& raw) {
  String out;
  out.reserve(raw.length());
  int pos = 0;
  int len = (int)raw.length();
  while (pos < len) {
    int lineEnd = raw.indexOf("\r\n", pos);
    if (lineEnd < 0) break;
    String sizeStr = raw.substring(pos, lineEnd);
    int semi = sizeStr.indexOf(';');
    if (semi >= 0) sizeStr = sizeStr.substring(0, semi);
    sizeStr.trim();
    if (sizeStr.length() == 0) {
      pos = lineEnd + 2;
      continue;
    }
    long chunkSize = strtol(sizeStr.c_str(), nullptr, 16);
    if (chunkSize <= 0) break;
    int dataStart = lineEnd + 2;
    if (dataStart + chunkSize > len) {
      out += raw.substring(dataStart);
      break;
    }
    out += raw.substring(dataStart, dataStart + chunkSize);
    pos = dataStart + chunkSize + 2;
  }
  return out.length() > 0 ? out : raw;
}

static String extractJsonField(const String& json, const char* key, int searchFrom) {
  String pat = String("\"") + key + "\"";
  int keyPos = json.indexOf(pat, searchFrom);
  if (keyPos < 0) return "";
  int colonPos = json.indexOf(':', keyPos + pat.length());
  if (colonPos < 0) return "";

  int p = colonPos + 1;
  int jLen = (int)json.length();
  while (p < jLen && (json[p] == ' ' || json[p] == '\t' || json[p] == '\r' || json[p] == '\n')) {
    p++;
  }
  if (p >= jLen || json[p] != '"') return "";

  String out;
  out.reserve(384);
  for (int i = p + 1; i < jLen; i++) {
    char c = json[i];
    if (c == '\\' && i + 1 < jLen) {
      char n = json[++i];
      if (n == 'n') out += '\n';
      else if (n == 't') out += '\t';
      else if (n == 'r') {}
      else if (n == '"' || n == '\\' || n == '/') out += n;
      else if (n == 'u' && i + 4 < jLen) {
        int h1 = hexVal(json[i + 1]);
        int h2 = hexVal(json[i + 2]);
        int h3 = hexVal(json[i + 3]);
        int h4 = hexVal(json[i + 4]);
        if (h1 >= 0 && h2 >= 0 && h3 >= 0 && h4 >= 0) {
          uint32_t cp = ((uint32_t)h1 << 12) | ((uint32_t)h2 << 8) | ((uint32_t)h3 << 4) | (uint32_t)h4;
          appendUtf8(out, cp);
          i += 4;
        }
      }
    } else if (c == '"') {
      break;
    } else {
      out += c;
    }
  }
  return out;
}

static String stripTagBlock(String text, const char* openTag, const char* closeTag) {
  int closeLen = strlen(closeTag);
  while (true) {
    int s = text.indexOf(openTag);
    if (s < 0) break;
    int e = text.indexOf(closeTag, s);
    if (e >= 0) {
      text.remove(s, (e + closeLen) - s);
    } else {
      text.remove(s);
      break;
    }
  }
  return text;
}

static String stripThinkTags(String text) {
  text = stripTagBlock(text, "<think>", "</think>");
  text = stripTagBlock(text, "<thinking>", "</thinking>");
  text.trim();
  return text;
}

static String extractAnswer(const String& json) {
  int msgPos = json.indexOf("\"message\"");
  int from = (msgPos >= 0) ? msgPos : 0;
  String ans = extractJsonField(json, "content", from);
  if (cfg.hideThink && ans.length() > 0) {
    ans = stripThinkTags(ans);
  }
  if (ans.length() > 0) return ans;

  String reason = extractJsonField(json, "reasoning_content", from);
  if (reason.length() > 0) {
    if (cfg.hideThink) {
      return "[未输出正文答案：模型耗尽了思考额度，请在后台开启「最大回复 Token 无限制」或换非思考模型]";
    }
    return "[思考未截断完] " + reason;
  }
  return "";
}

static void parseUrl(const String& url, bool& isHttps, String& hostPort, String& host, int& port, String& path) {
  isHttps = url.startsWith("https://");
  String rest = isHttps ? url.substring(8) : (url.startsWith("http://") ? url.substring(7) : url);
  int slashIdx = rest.indexOf('/');
  hostPort = (slashIdx >= 0) ? rest.substring(0, slashIdx) : rest;
  path     = (slashIdx >= 0) ? rest.substring(slashIdx) : "/";
  host     = hostPort;
  port     = isHttps ? 443 : 80;
  int colonIdx = hostPort.indexOf(':');
  if (colonIdx >= 0) {
    host = hostPort.substring(0, colonIdx);
    port = hostPort.substring(colonIdx + 1).toInt();
  }
}

static String deriveModelsUrl(String apiUrl) {
  apiUrl.trim();
  int q = apiUrl.indexOf('?');
  if (q >= 0) apiUrl = apiUrl.substring(0, q);
  if (apiUrl.endsWith("/chat/completions")) {
    return apiUrl.substring(0, apiUrl.length() - 17) + "/models";
  }
  if (apiUrl.endsWith("/completions")) {
    return apiUrl.substring(0, apiUrl.length() - 12) + "/models";
  }
  if (apiUrl.endsWith("/models")) {
    return apiUrl;
  }
  if (apiUrl.endsWith("/v1/")) return apiUrl + "models";
  if (apiUrl.endsWith("/v1"))  return apiUrl + "/models";
  if (apiUrl.endsWith("/"))    return apiUrl + "v1/models";
  return apiUrl + "/v1/models";
}

// ==================== 多 Wi-Fi 自动连接 ====================
static bool connectBestWifi(bool allowAbort, uint32_t expectedJob) {
  bool anyConfigured = false;
  for (int i = 0; i < MAX_WIFI_SLOTS; i++) {
    if (cfg.wifiSsid[i].length() > 0) anyConfigured = true;
  }
  if (!anyConfigured) return false;

  if (currentMode == MODE_ADMIN_PORTAL) {
    WiFi.mode(WIFI_AP_STA);
  } else {
    WiFi.mode(WIFI_STA);
  }
  WiFi.setSleep(false);

  for (int i = 0; i < MAX_WIFI_SLOTS; i++) {
    if (allowAbort && (abortAiFlag || currentJobId != expectedJob)) return false;
    if (cfg.wifiSsid[i].length() == 0) continue;

    logEvent("尝试连接 Wi-Fi #" + String(i + 1) + ": " + cfg.wifiSsid[i]);
    WiFi.begin(cfg.wifiSsid[i].c_str(), cfg.wifiPass[i].c_str());

    int tries = 0;
    while (WiFi.status() != WL_CONNECTED && tries < 25) {
      if (allowAbort && (abortAiFlag || currentJobId != expectedJob)) {
        WiFi.disconnect(false);
        return false;
      }
      feedWdtSafe();
      delay(250);
      tries++;
    }
    if (WiFi.status() == WL_CONNECTED) {
      logEvent("Wi-Fi 已连接，IP: " + WiFi.localIP().toString());
      return true;
    }
    WiFi.disconnect(false);
  }
  logEvent("全部 Wi-Fi 槽位连接失败");
  return false;
}

static void wifiConnectWorker(void* param) {
  uint32_t myJob = (uint32_t)(uintptr_t)param;

  if (!abortAiFlag && currentJobId == myJob) {
    initCamera();
  }
  if (!abortAiFlag && currentJobId == myJob && WiFi.status() != WL_CONNECTED) {
    bool ok = connectBestWifi(true, myJob);
    if (!ok && !abortAiFlag && currentJobId == myJob && currentMode == MODE_AI_WORK) {
      pendingAdminFallback = true;
    }
  }
  if (!abortAiFlag && currentJobId == myJob && WiFi.status() == WL_CONNECTED) {
    touchActivity();
    onDisplayShowStatus("AI模式就绪：单击BOOT防抖拍照 | 双击0延迟秒切计算器 | 长按2.5s进后台");
  }

  wifiConnecting = false;
  wifiTaskHandle = nullptr;
  vTaskDelete(nullptr);
}

// ==================== 通用 HTTPS/HTTP 请求（POST 识图 + GET 自动获取模型列表） ====================
static bool httpRequestRaw(const String& method, const String& url, const String& apiKey,
                           const char* body, size_t payloadLen,
                           String& outStatusLine, String& outBody, String& outErr,
                           bool allowAbort, uint32_t expectedJob, size_t maxRespBytes = 32768) {
  auto isCancelled = [&]() -> bool {
    return allowAbort && (abortAiFlag || currentJobId != expectedJob);
  };

  if (isCancelled()) { outErr = "已中断"; return false; }
  if (WiFi.status() != WL_CONNECTED) { outErr = "未连接 Wi-Fi"; return false; }
  if (url.length() < 8 || apiKey.length() < 4) { outErr = "请先填写 API URL 和 API Key"; return false; }

  bool isHttps = true;
  String hostPort, host, path;
  int port = 443;
  parseUrl(url, isHttps, hostPort, host, port, path);

  WiFiClient plainClient;
  WiFiClientSecure tlsClient;
  plainClient.setTimeout((unsigned long)cfg.timeoutSec * 1000UL); // Stream::setTimeout 单位是毫秒
  tlsClient.setInsecure(); // 开源自托管中转站兼容模式；商用时替换为 setCACert(ROOT_CA)
  tlsClient.setTimeout(cfg.timeoutSec);
  tlsClient.setHandshakeTimeout(20);
  Client* net = isHttps ? (Client*)&tlsClient : (Client*)&plainClient;

  if (!net->connect(host.c_str(), port)) {
    outErr = "无法连接服务器 " + hostPort;
    return false;
  }
  if (isCancelled()) { net->stop(); outErr = "已中断"; return false; }

  String reqHeader =
    method + " " + path + " HTTP/1.1\r\n" +
    "Host: " + hostPort + "\r\n" +
    "User-Agent: ESP32-S3\r\n" +
    "Authorization: Bearer " + apiKey + "\r\n" +
    "Accept-Encoding: identity\r\n";

  if (payloadLen > 0) {
    reqHeader += "Content-Type: application/json\r\n";
    reqHeader += "Content-Length: " + String(payloadLen) + "\r\n";
  }
  reqHeader += "Connection: close\r\n\r\n";

  if (net->write((const uint8_t*)reqHeader.c_str(), reqHeader.length()) != reqHeader.length()) {
    net->stop();
    outErr = "请求头发送失败";
    return false;
  }

  if (payloadLen > 0 && body != nullptr) {
    size_t sent = 0;
    while (sent < payloadLen) {
      if (isCancelled()) { net->stop(); outErr = "已中断"; return false; }
      feedWdtSafe();
      size_t chunk = payloadLen - sent;
      if (chunk > 1024) chunk = 1024;
      size_t w = net->write((const uint8_t*)(body + sent), chunk);
      if (w == 0) { outErr = "上传中断"; net->stop(); return false; }
      sent += w;
      delay(2);
    }
  }
  net->flush();

  unsigned long waitStart = millis();
  unsigned long waitLimit = (unsigned long)cfg.timeoutSec * 1000UL;
  unsigned long lastBeat  = 0;
  while (!net->available() && net->connected() && (millis() - waitStart < waitLimit)) {
    if (isCancelled()) { net->stop(); outErr = "已中断"; return false; }
    if (allowAbort && (millis() - lastBeat >= 2000)) {
      lastBeat = millis();
      int sec = (int)((millis() - waitStart) / 1000UL);
      String tip = "AI 思考中 " + String(sec) + "s...（随时双击 BOOT 秒切计算器）";
      onDisplayShowStatus(tip.c_str());
    }
    feedWdtSafe();
    delay(20);
  }
  if (isCancelled()) { net->stop(); outErr = "已中断"; return false; }
  if (!net->available()) { outErr = "等待服务器超时"; net->stop(); return false; }

  outStatusLine = net->readStringUntil('\n');
  outStatusLine.trim();

  bool isChunked = false;
  while (net->connected() || net->available()) {
    if (isCancelled()) { net->stop(); outErr = "已中断"; return false; }
    feedWdtSafe();
    String line = net->readStringUntil('\n');
    if (line == "\r" || line.length() == 0) break;
    String lower = line;
    lower.toLowerCase();
    if (lower.indexOf("transfer-encoding:") >= 0 && lower.indexOf("chunked") >= 0) {
      isChunked = true;
    }
  }

  outBody = "";
  outBody.reserve(2048);
  uint8_t rbuf[257];
  unsigned long readStart = millis();
  while ((net->connected() || net->available()) && (millis() - readStart < 15000)) {
    if (isCancelled()) { net->stop(); outErr = "已中断"; return false; }
    feedWdtSafe();
    int avail = net->available();
    if (avail > 0) {
      int toRead = avail > 256 ? 256 : avail;
      int n = net->read(rbuf, toRead);
      if (n > 0) {
        if (outBody.length() < maxRespBytes) {
          size_t remain = maxRespBytes - outBody.length();
          int keep = ((size_t)n > remain) ? (int)remain : n;
          outBody.concat((const char*)rbuf, keep);
        }
        readStart = millis();
      }
    } else {
      delay(10);
    }
  }
  net->stop();

  if (isChunked) outBody = decodeChunkedBody(outBody);
  return true;
}

static bool postToAI(const String& url, const String& apiKey, const char* body, size_t payloadLen,
                     String& outAnswer, String& outStatus, bool allowAbort, uint32_t expectedJob) {
  unsigned long t0 = millis();
  String statusLine, resp, err;
  if (!httpRequestRaw("POST", url, apiKey, body, payloadLen, statusLine, resp, err, allowAbort, expectedJob, 65536)) {
    outStatus = err;
    return false;
  }
  float sec = (millis() - t0) / 1000.0f;
  outStatus = statusLine + " (" + String(sec, 1) + "s)";
  outAnswer = extractAnswer(resp);
  if (outAnswer.length() == 0) outAnswer = resp.substring(0, 400);
  return statusLine.indexOf(" 200") >= 0;
}

// 一键从 OpenAI 兼容 /v1/models 自动获取模型列表（支持最大 128KB 响应与 120 个模型）
static bool fetchModelsFromApi(const String& chatUrl, const String& apiKey,
                               String& outModelsJson, String& outErr) {
  String modelsUrl = deriveModelsUrl(chatUrl);
  String statusLine, resp;
  if (!httpRequestRaw("GET", modelsUrl, apiKey, nullptr, 0, statusLine, resp, outErr, false, currentJobId, 131072)) {
    return false;
  }
  if (statusLine.indexOf(" 200") < 0) {
    outErr = statusLine + " | " + resp.substring(0, 120);
    return false;
  }

  int dataPos = resp.indexOf("\"data\"");
  int searchPos = (dataPos >= 0) ? dataPos : 0;
  outModelsJson = "[";
  int count = 0;
  while (count < MAX_MODEL_ITEMS) {
    int idPos = resp.indexOf("\"id\"", searchPos);
    if (idPos < 0) break;
    String modelId = extractJsonField(resp, "id", idPos);
    String quoted = "\"" + jsonEscape(modelId) + "\"";
    if (modelId.length() > 0 && modelId.length() < 100 && outModelsJson.indexOf(quoted) < 0) {
      if (count > 0) outModelsJson += ",";
      outModelsJson += quoted;
      count++;
    }
    searchPos = idPos + 4;
  }
  outModelsJson += "]";

  if (count == 0) {
    outErr = "接口返回200但未解析到模型列表（请手动填写模型名）";
    return false;
  }
  logEvent("自动获取模型成功，共 " + String(count) + " 个");
  return true;
}

// ==================== Core 0 后台异步拍照解题任务 ====================
static void aiWorkerTask(void* param) {
  uint32_t myJob = (uint32_t)(uintptr_t)param;
  ApiProfile api = activeApiCfg(); // 按值拷贝，避免跨核修改 cfg 时的竞态

  if (!cameraReady && !initCamera()) {
    aiBusy = false; aiTaskHandle = nullptr; vTaskDelete(nullptr); return;
  }
  if (WiFi.status() != WL_CONNECTED) {
    if (!connectBestWifi(true, myJob)) {
      aiBusy = false; aiTaskHandle = nullptr; vTaskDelete(nullptr); return;
    }
  }

  logEvent("开始防抖拍照...");
  onDisplayShowStatus("正在防抖拍照...");
  uint8_t* jpegBuf = nullptr;
  size_t   jpegLen = 0;
  if (!captureBestJpegToPsram(&jpegBuf, &jpegLen, myJob)) {
    if (!abortAiFlag && currentJobId == myJob) logEvent("拍照失败");
    aiBusy = false; aiTaskHandle = nullptr; vTaskDelete(nullptr); return;
  }

  String tokParam   = (cfg.unlimitedTokens || cfg.maxTokens <= 0) ? "" : (",\"max_tokens\":" + String(cfg.maxTokens));
  String thinkParam = cfg.noCloudThink ? ",\"enable_thinking\":false" : "";
  String prefix =
    String("{\"model\":\"") + jsonEscape(api.model) + "\"" +
    tokParam + thinkParam +
    ",\"messages\":[{\"role\":\"user\",\"content\":["
    "{\"type\":\"text\",\"text\":\"" + jsonEscape(cfg.systemPrompt) + "\"},"
    "{\"type\":\"image_url\",\"image_url\":{\"url\":\"data:image/jpeg;base64,";
  String suffix = "\"}}]}]}";

  size_t b64Size  = ((jpegLen + 2) / 3) * 4;
  size_t totalLen = prefix.length() + b64Size + suffix.length();
  char* body = (char*)ps_malloc(totalLen + 1);
  if (!body) {
    free(jpegBuf);
    logEvent("PSRAM 分配失败");
    aiBusy = false; aiTaskHandle = nullptr; vTaskDelete(nullptr); return;
  }

  memcpy(body, prefix.c_str(), prefix.length());
  size_t actualB64 = base64Encode(jpegBuf, jpegLen, body + prefix.length());
  memcpy(body + prefix.length() + actualB64, suffix.c_str(), suffix.length());
  size_t payloadLen = prefix.length() + actualB64 + suffix.length();
  body[payloadLen] = '\0';
  free(jpegBuf);

  if (!abortAiFlag && currentJobId == myJob) {
    logEvent("上传 " + String((unsigned)payloadLen) + "B -> " + api.model);
    onDisplayShowStatus("已上传，等待 AI 思考...");
    String answer, status;
    bool ok = postToAI(api.url, api.key, body, payloadLen, answer, status, true, myJob);

    if (!abortAiFlag && currentJobId == myJob && currentMode == MODE_AI_WORK) {
      touchActivity();
      logEvent("AI 返回: " + status);
      Serial.println("========== AI 回答 ==========");
      Serial.println(answer);
      Serial.println("=============================");
      if (ok) pushHistory(answer);
    } else {
      logEvent("已切回计算器或任务过期，结果已静默丢弃");
    }
  }

  free(body);
  aiBusy = false;
  aiTaskHandle = nullptr;
  vTaskDelete(nullptr);
}

static void triggerAsyncCapture() {
  if (wifiConnecting || needWifiReconnect) {
    Serial.println("正在后台连接 Wi-Fi，请稍等 2 秒再拍照（或双击 BOOT 秒切计算器）...");
    return;
  }
  if (aiBusy) {
    Serial.println("上一道题正在上传思考中（如需取消请直接双击 BOOT 秒切回计算器）...");
    return;
  }
  abortAiFlag = false;
  aiBusy = true;
  uint32_t myJob = ++currentJobId;
  if (xTaskCreatePinnedToCore(aiWorkerTask, "ai_worker", 16384, (void*)(uintptr_t)myJob, 1, &aiTaskHandle, 0) != pdPASS) {
    aiBusy = false;
    aiTaskHandle = nullptr;
    logEvent("后台 AI 任务创建失败");
  }
}
