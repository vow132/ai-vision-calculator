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

static const size_t JSON_NOT_FOUND = (size_t)-1;

static bool parseHex4(const char* p, uint32_t& out) {
  int h1 = hexVal(p[0]);
  int h2 = hexVal(p[1]);
  int h3 = hexVal(p[2]);
  int h4 = hexVal(p[3]);
  if (h1 < 0 || h2 < 0 || h3 < 0 || h4 < 0) return false;
  out = ((uint32_t)h1 << 12) | ((uint32_t)h2 << 8) | ((uint32_t)h3 << 4) | (uint32_t)h4;
  return true;
}

static bool parseChunkSizeHex(const char* s, size_t lineLen, size_t& outSize) {
  size_t i = 0;
  while (i < lineLen && (s[i] == ' ' || s[i] == '\t')) i++;
  if (i >= lineLen) return false;
  size_t val = 0;
  size_t digits = 0;
  while (i < lineLen) {
    char c = s[i];
    if (c == ';' || c == ' ' || c == '\t') break;
    int hv = hexVal(c);
    if (hv < 0) return false;
    if (digits >= 8) return false; // 防溢出（单块上限 2^32 - 1）
    val = (val << 4) | (size_t)hv;
    digits++;
    i++;
  }
  if (digits == 0) return false;
  outSize = val;
  return true;
}

// 检查 HTTP chunked 响应是否已完整收到终止块 0\r\n...\r\n
static bool isChunkedComplete(const char* buf, size_t len) {
  size_t pos = 0;
  while (pos < len) {
    const char* nl = (const char*)memchr(buf + pos, '\n', len - pos);
    if (!nl) return false;
    size_t lineEnd = (size_t)(nl - buf);
    size_t lineLen = lineEnd - pos;
    if (lineLen > 0 && buf[pos + lineLen - 1] == '\r') lineLen--;
    if (lineLen == 0) {
      pos = lineEnd + 1;
      continue;
    }
    size_t chunkSize = 0;
    if (!parseChunkSizeHex(buf + pos, lineLen, chunkSize)) return false;
    size_t dataStart = lineEnd + 1;
    if (chunkSize == 0) {
      // 终止块后遇到空行（兼容无 trailer 与带 trailer）
      if (dataStart < len && buf[dataStart] == '\n') return true;
      if (dataStart + 1 < len && buf[dataStart] == '\r' && buf[dataStart + 1] == '\n') return true;
      size_t tp = dataStart;
      while (tp < len) {
        const char* tnl = (const char*)memchr(buf + tp, '\n', len - tp);
        if (!tnl) return false;
        size_t tEnd = (size_t)(tnl - buf);
        size_t tLen = tEnd - tp;
        if (tLen > 0 && buf[tp + tLen - 1] == '\r') tLen--;
        if (tLen == 0) return true;
        tp = tEnd + 1;
      }
      return false;
    }
    if (chunkSize > len - dataStart) return false;
    pos = dataStart + chunkSize;
    if (pos >= len) return false;
    if (buf[pos] == '\r') {
      if (pos + 1 >= len) return false;
      if (buf[pos + 1] == '\n') pos += 2;
      else pos += 1;
    } else if (buf[pos] == '\n') {
      pos += 1;
    } else {
      return false;
    }
  }
  return false;
}

// 原地解码 HTTP chunked 响应体（零额外内存分配；若非合法 chunked 格式则原样保留）
static size_t decodeChunkedInPlace(char* buf, size_t len) {
  if (!buf || len == 0) return 0;
  size_t readPos = 0;
  size_t writePos = 0;
  bool sawValidChunk = false;

  while (readPos < len) {
    const char* nl = (const char*)memchr(buf + readPos, '\n', len - readPos);
    if (!nl) break;
    size_t lineEnd = (size_t)(nl - buf);
    size_t lineLen = lineEnd - readPos;
    if (lineLen > 0 && buf[readPos + lineLen - 1] == '\r') lineLen--;
    if (lineLen == 0) {
      readPos = lineEnd + 1;
      continue;
    }
    size_t chunkSize = 0;
    if (!parseChunkSizeHex(buf + readPos, lineLen, chunkSize)) {
      if (!sawValidChunk) return len; // 非 chunked 内容，原样保留
      break;
    }
    sawValidChunk = true;
    size_t dataStart = lineEnd + 1;
    if (chunkSize == 0) break;
    if (chunkSize > len - dataStart) {
      size_t remain = len - dataStart;
      if (remain > 0 && writePos != dataStart) {
        memmove(buf + writePos, buf + dataStart, remain);
      }
      writePos += remain;
      break;
    }
    if (writePos != dataStart) {
      memmove(buf + writePos, buf + dataStart, chunkSize);
    }
    writePos += chunkSize;
    readPos = dataStart + chunkSize;
    if (readPos < len && buf[readPos] == '\r') readPos++;
    if (readPos < len && buf[readPos] == '\n') readPos++;
  }

  if (!sawValidChunk) return len;
  buf[writePos] = '\0';
  return writePos;
}

static void skipJsonWs(const char* json, size_t len, size_t& pos) {
  while (pos < len) {
    char c = json[pos];
    if (c == ' ' || c == '\t' || c == '\r' || c == '\n') pos++;
    else break;
  }
}

static bool decodeJsonStringAt(const char* json, size_t len, size_t quotePos, String& out, size_t* endPos = nullptr) {
  out = "";
  if (!json || quotePos >= len || json[quotePos] != '"') return false;
  out.reserve(256);
  size_t i = quotePos + 1;
  while (i < len) {
    char c = json[i];
    if (c == '\\' && i + 1 < len) {
      char n = json[++i];
      if (n == 'n') out += '\n';
      else if (n == 't') out += '\t';
      else if (n == 'r') {}
      else if (n == 'b') out += '\b';
      else if (n == 'f') out += '\f';
      else if (n == '"' || n == '\\' || n == '/') out += n;
      else if (n == 'u' && i + 4 < len) {
        uint32_t cp = 0;
        if (parseHex4(json + i + 1, cp)) {
          i += 4;
          if (cp >= 0xD800 && cp <= 0xDBFF) {
            uint32_t low = 0;
            if (i + 6 < len && json[i + 1] == '\\' && json[i + 2] == 'u' &&
                parseHex4(json + i + 3, low) && low >= 0xDC00 && low <= 0xDFFF) {
              uint32_t full = 0x10000U + (((cp - 0xD800U) << 10) | (low - 0xDC00U));
              appendUtf8(out, full);
              i += 6;
            } else {
              appendUtf8(out, 0xFFFD); // 孤立高代理替换为占位符
            }
          } else if (cp >= 0xDC00 && cp <= 0xDFFF) {
            appendUtf8(out, 0xFFFD);   // 孤立低代理替换为占位符
          } else {
            appendUtf8(out, cp);
          }
        }
      }
    } else if (c == '"') {
      if (endPos) *endPos = i + 1;
      return true;
    } else {
      out += c;
    }
    i++;
  }
  if (endPos) *endPos = len;
  return true;
}

static size_t skipJsonStringRaw(const char* json, size_t len, size_t quotePos) {
  size_t i = quotePos + 1;
  while (i < len) {
    char c = json[i];
    if (c == '\\') {
      i += 2;
      continue;
    }
    if (c == '"') return i + 1;
    i++;
  }
  return len;
}

static size_t findMatchingClose(const char* json, size_t len, size_t openPos, char openCh, char closeCh) {
  if (openPos >= len || json[openPos] != openCh) return len;
  int depth = 0;
  size_t i = openPos;
  while (i < len) {
    char c = json[i];
    if (c == '"') {
      i = skipJsonStringRaw(json, len, i);
      continue;
    }
    if (c == openCh) depth++;
    else if (c == closeCh) {
      depth--;
      if (depth == 0) return i;
    }
    i++;
  }
  return len;
}

// 语法感知 JSON 键查找：跳过字符串字面量，仅匹配对象键，返回对应值的起始偏移
static size_t findJsonKeyValue(const char* json, size_t len,
                               size_t startPos, size_t endLimit,
                               const char* targetKey, int targetDepth) {
  if (!json || !targetKey || startPos >= len) return JSON_NOT_FOUND;
  if (endLimit > len) endLimit = len;
  size_t keyLen = strlen(targetKey);
  int braceDepth   = 0;
  int bracketDepth = 0;
  bool containerIsObj[48];
  int stackTop = 0;

  size_t i = startPos;
  while (i < endLimit) {
    char c = json[i];
    if (c == '{') {
      braceDepth++;
      if (stackTop < 48) containerIsObj[stackTop] = true;
      stackTop++;
      i++;
    } else if (c == '}') {
      braceDepth--;
      if (stackTop > 0) stackTop--;
      i++;
      if (braceDepth < 0) break;
      if (braceDepth == 0 && json[startPos] == '{') break;
    } else if (c == '[') {
      bracketDepth++;
      if (stackTop < 48) containerIsObj[stackTop] = false;
      stackTop++;
      i++;
    } else if (c == ']') {
      bracketDepth--;
      if (stackTop > 0) stackTop--;
      i++;
      if (bracketDepth < 0) break;
      if (bracketDepth == 0 && braceDepth == 0 && json[startPos] == '[') break;
    } else if (c == '"') {
      size_t strEnd = skipJsonStringRaw(json, endLimit, i);
      bool inObj = (stackTop > 0 && stackTop <= 48) ? containerIsObj[stackTop - 1] : false;
      size_t after = strEnd;
      skipJsonWs(json, endLimit, after);
      if (inObj && after < endLimit && json[after] == ':' &&
          (targetDepth < 0 || braceDepth == targetDepth)) {
        size_t rawKeyLen = (strEnd >= i + 2) ? (strEnd - i - 2) : 0;
        if (rawKeyLen == keyLen && memcmp(json + i + 1, targetKey, keyLen) == 0) {
          size_t valPos = after + 1;
          skipJsonWs(json, endLimit, valPos);
          return (valPos < endLimit) ? valPos : JSON_NOT_FOUND;
        }
      }
      i = strEnd;
    } else {
      i++;
    }
  }
  return JSON_NOT_FOUND;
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

static String extractArrayTextContent(const char* json, size_t len, size_t arrStart) {
  size_t arrEnd = findMatchingClose(json, len, arrStart, '[', ']');
  String combined;
  size_t p = arrStart + 1;
  while (p < arrEnd) {
    skipJsonWs(json, arrEnd, p);
    if (p >= arrEnd) break;
    if (json[p] == '{') {
      size_t objEnd = findMatchingClose(json, arrEnd, p, '{', '}');
      size_t txtVal = findJsonKeyValue(json, arrEnd, p, objEnd < arrEnd ? objEnd + 1 : arrEnd, "text", 1);
      if (txtVal != JSON_NOT_FOUND && json[txtVal] == '"') {
        String part;
        decodeJsonStringAt(json, arrEnd, txtVal, part);
        combined += part;
      }
      p = (objEnd < arrEnd) ? (objEnd + 1) : arrEnd;
    } else if (json[p] == '"') {
      String part;
      size_t nextP = p + 1;
      decodeJsonStringAt(json, arrEnd, p, part, &nextP);
      combined += part;
      p = nextP;
    } else {
      p++;
    }
  }
  return combined;
}

static size_t findMessageObject(const char* json, size_t len) {
  // 1) 优先从 choices 数组内找 value 为对象 { 的 "message" 键
  size_t choicesVal = findJsonKeyValue(json, len, 0, len, "choices", -1);
  if (choicesVal != JSON_NOT_FOUND && json[choicesVal] == '[') {
    size_t choicesEnd = findMatchingClose(json, len, choicesVal, '[', ']');
    size_t p = choicesVal + 1;
    while (p < choicesEnd) {
      skipJsonWs(json, choicesEnd, p);
      if (p >= choicesEnd) break;
      if (json[p] == '{') {
        size_t objEnd = findMatchingClose(json, choicesEnd, p, '{', '}');
        size_t msgVal = findJsonKeyValue(json, choicesEnd, p, objEnd < choicesEnd ? objEnd + 1 : choicesEnd, "message", 1);
        if (msgVal != JSON_NOT_FOUND && json[msgVal] == '{') return msgVal;
        p = (objEnd < choicesEnd) ? (objEnd + 1) : choicesEnd;
      } else if (json[p] == '"') {
        p = skipJsonStringRaw(json, choicesEnd, p);
      } else {
        p++;
      }
    }
  }

  // 2) 回退：全局查找值以 '{' 开头的 "message" 键（排除 {"error":{"message":"..."}}）
  size_t i = 0;
  while (i < len) {
    char c = json[i];
    if (c == '"') {
      size_t strEnd = skipJsonStringRaw(json, len, i);
      size_t after = strEnd;
      skipJsonWs(json, len, after);
      if (after < len && json[after] == ':' && strEnd >= i + 2 && strEnd - i - 2 == 7 && memcmp(json + i + 1, "message", 7) == 0) {
        size_t valPos = after + 1;
        skipJsonWs(json, len, valPos);
        if (valPos < len && json[valPos] == '{') return valPos;
      }
      i = strEnd;
    } else {
      i++;
    }
  }
  return JSON_NOT_FOUND;
}

static String extractAnswer(const char* json, size_t len, bool hideThink) {
  if (!json || len == 0) return "";
  size_t msgPos = findMessageObject(json, len);
  if (msgPos == JSON_NOT_FOUND) return "";
  size_t msgEnd = findMatchingClose(json, len, msgPos, '{', '}');
  size_t searchEnd = (msgEnd < len) ? (msgEnd + 1) : len;

  String ans;
  size_t contentVal = findJsonKeyValue(json, searchEnd, msgPos, searchEnd, "content", 1);
  if (contentVal != JSON_NOT_FOUND) {
    if (json[contentVal] == '"') {
      decodeJsonStringAt(json, searchEnd, contentVal, ans);
    } else if (json[contentVal] == '[') {
      ans = extractArrayTextContent(json, searchEnd, contentVal);
    }
  }
  if (hideThink && ans.length() > 0) {
    ans = stripThinkTags(ans);
  }
  if (ans.length() > 0) return ans;

  String reason;
  size_t reasonVal = findJsonKeyValue(json, searchEnd, msgPos, searchEnd, "reasoning_content", 1);
  if (reasonVal != JSON_NOT_FOUND && json[reasonVal] == '"') {
    decodeJsonStringAt(json, searchEnd, reasonVal, reason);
  } else {
    reasonVal = findJsonKeyValue(json, searchEnd, msgPos, searchEnd, "reasoning", 1);
    if (reasonVal != JSON_NOT_FOUND && json[reasonVal] == '"') {
      decodeJsonStringAt(json, searchEnd, reasonVal, reason);
    }
  }
  if (reason.length() > 0) {
    if (hideThink) {
      return "[未输出正文答案：模型耗尽了思考额度，请在后台开启「最大回复 Token 无限制」或换非思考模型]";
    }
    return "[思考未截断完] " + reason;
  }
  return "";
}

static bool extractModelsJsonFromBuffer(const char* resp, size_t respLen, String& outModelsJson, int& outCount) {
  outModelsJson = "[";
  outCount = 0;
  if (!resp || respLen == 0) {
    outModelsJson += "]";
    return false;
  }

  size_t arrStart = findJsonKeyValue(resp, respLen, 0, respLen, "data", 1);
  if (arrStart == JSON_NOT_FOUND || resp[arrStart] != '[') {
    arrStart = findJsonKeyValue(resp, respLen, 0, respLen, "data", -1);
  }
  if (arrStart == JSON_NOT_FOUND || resp[arrStart] != '[') {
    size_t first = 0;
    skipJsonWs(resp, respLen, first);
    if (first < respLen && resp[first] == '[') {
      arrStart = first;
    } else {
      outModelsJson += "]";
      return false;
    }
  }

  size_t arrEnd = findMatchingClose(resp, respLen, arrStart, '[', ']');
  size_t p = arrStart + 1;
  while (p < arrEnd && outCount < MAX_MODEL_ITEMS) {
    skipJsonWs(resp, arrEnd, p);
    if (p >= arrEnd) break;
    if (resp[p] == '{') {
      size_t objEnd = findMatchingClose(resp, arrEnd, p, '{', '}');
      size_t objLimit = (objEnd < arrEnd) ? (objEnd + 1) : arrEnd;
      size_t idVal = findJsonKeyValue(resp, objLimit, p, objLimit, "id", 1);
      if (idVal != JSON_NOT_FOUND && resp[idVal] == '"') {
        String modelId;
        decodeJsonStringAt(resp, objLimit, idVal, modelId);
        if (modelId.length() > 0 && modelId.length() < 100 && !modelId.startsWith("modelperm-")) {
          String quoted = "\"" + jsonEscape(modelId) + "\"";
          if (outModelsJson.indexOf(quoted) < 0) {
            if (outCount > 0) outModelsJson += ",";
            outModelsJson += quoted;
            outCount++;
          }
        }
      }
      p = (objEnd < arrEnd) ? (objEnd + 1) : arrEnd;
    } else if (resp[p] == '"') {
      p = skipJsonStringRaw(resp, arrEnd, p);
    } else {
      p++;
    }
  }
  outModelsJson += "]";
  return outCount > 0;
}

static void parseUrl(const String& rawUrl, bool& isHttps, String& hostPort, String& host, int& port, String& path) {
  String url = rawUrl;
  url.trim();
  String lower = url;
  lower.toLowerCase();
  if (lower.startsWith("https://")) {
    isHttps = true;
  } else if (lower.startsWith("http://")) {
    isHttps = false;
  } else {
    isHttps = true;
  }
  String rest = lower.startsWith("https://") ? url.substring(8) : (lower.startsWith("http://") ? url.substring(7) : url);
  int slashIdx = rest.indexOf('/');
  hostPort = (slashIdx >= 0) ? rest.substring(0, slashIdx) : rest;
  path     = (slashIdx >= 0) ? rest.substring(slashIdx) : "/";
  host     = hostPort;
  port     = isHttps ? 443 : 80;
  int colonIdx = hostPort.indexOf(':');
  if (colonIdx >= 0) {
    host = hostPort.substring(0, colonIdx);
    int parsedPort = hostPort.substring(colonIdx + 1).toInt();
    if (parsedPort >= 1 && parsedPort <= 65535) {
      port = parsedPort;
    }
  }
}

static String deriveModelsUrl(String apiUrl) {
  apiUrl.trim();
  int q = apiUrl.indexOf('?');
  if (q >= 0) apiUrl = apiUrl.substring(0, q);
  while (apiUrl.length() > 1 && apiUrl.endsWith("/")) {
    apiUrl.remove(apiUrl.length() - 1);
  }
  if (apiUrl.endsWith("/chat/completions")) {
    return apiUrl.substring(0, apiUrl.length() - 17) + "/models";
  }
  if (apiUrl.endsWith("/completions")) {
    return apiUrl.substring(0, apiUrl.length() - 12) + "/models";
  }
  if (apiUrl.endsWith("/models")) {
    return apiUrl;
  }
  if (apiUrl.endsWith("/v1")) {
    return apiUrl + "/models";
  }
  return apiUrl + "/v1/models";
}

// ==================== 多 Wi-Fi 自动连接（记忆上次成功槽位 + AI模式按信号强度择优） ====================
static int lastGoodWifiSlot = -1;

static int parseHttpStatusCode(const String& statusLine) {
  int sp = statusLine.indexOf(' ');
  if (sp < 0) return 0;
  size_t i = (size_t)sp + 1;
  while (i < statusLine.length() && statusLine[i] == ' ') i++;
  if (i + 2 >= statusLine.length()) return 0;
  char c0 = statusLine[i], c1 = statusLine[i + 1], c2 = statusLine[i + 2];
  if (c0 < '0' || c0 > '9' || c1 < '0' || c1 > '9' || c2 < '0' || c2 > '9') return 0;
  return (c0 - '0') * 100 + (c1 - '0') * 10 + (c2 - '0');
}

static bool connectBestWifi(bool allowAbort, uint32_t expectedJob) {
  String ssids[MAX_WIFI_SLOTS];
  String passes[MAX_WIFI_SLOTS];
  snapshotWifiCreds(ssids, passes);

  int configuredCount = 0;
  for (int i = 0; i < MAX_WIFI_SLOTS; i++) {
    if (ssids[i].length() > 0) configuredCount++;
  }
  if (configuredCount == 0) return false;

  bool inAdminPortal = (currentMode == MODE_ADMIN_PORTAL);
  if (inAdminPortal) {
    WiFi.mode(WIFI_AP_STA);
  } else {
    WiFi.mode(WIFI_STA);
  }
  WiFi.setSleep(false);

  int order[MAX_WIFI_SLOTS];
  int orderLen = 0;
  bool added[MAX_WIFI_SLOTS] = { false, false, false };

  // 仅在纯 STA 模式且配置了多个热点时扫描按 RSSI 排序（后台 AP+STA 下禁止扫描，防止踢掉手机热点）
  if (!inAdminPortal && configuredCount > 1) {
    feedWdtSafe();
    int found = WiFi.scanNetworks(false, false, false, 150);
    if (found > 0) {
      int bestRssi[MAX_WIFI_SLOTS];
      for (int i = 0; i < MAX_WIFI_SLOTS; i++) bestRssi[i] = -999;
      for (int k = 0; k < found; k++) {
        String s = WiFi.SSID(k);
        int rssi = WiFi.RSSI(k);
        for (int i = 0; i < MAX_WIFI_SLOTS; i++) {
          if (ssids[i].length() > 0 && s == ssids[i] && rssi > bestRssi[i]) {
            bestRssi[i] = rssi;
          }
        }
      }
      for (int pick = 0; pick < MAX_WIFI_SLOTS; pick++) {
        int bestIdx = -1;
        int topRssi = -999;
        for (int i = 0; i < MAX_WIFI_SLOTS; i++) {
          if (!added[i] && bestRssi[i] > topRssi) {
            topRssi = bestRssi[i];
            bestIdx = i;
          }
        }
        if (bestIdx < 0) break;
        order[orderLen++] = bestIdx;
        added[bestIdx] = true;
      }
    }
    WiFi.scanDelete();
  }

  // 未被扫描到的槽位（含隐藏 SSID 或 AP+STA 模式）：优先尝试上次成功的槽位
  if (lastGoodWifiSlot >= 0 && lastGoodWifiSlot < MAX_WIFI_SLOTS &&
      ssids[lastGoodWifiSlot].length() > 0 && !added[lastGoodWifiSlot]) {
    order[orderLen++] = lastGoodWifiSlot;
    added[lastGoodWifiSlot] = true;
  }
  for (int i = 0; i < MAX_WIFI_SLOTS; i++) {
    if (ssids[i].length() > 0 && !added[i]) {
      order[orderLen++] = i;
      added[i] = true;
    }
  }

  for (int idx = 0; idx < orderLen; idx++) {
    int slot = order[idx];
    if (allowAbort && (abortAiFlag || currentJobId != expectedJob)) return false;

    logEvent("尝试连接 Wi-Fi #" + String(slot + 1) + ": " + ssids[slot]);
    WiFi.begin(ssids[slot].c_str(), passes[slot].c_str());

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
      lastGoodWifiSlot = slot;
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

  // 先连 Wi-Fi 再启摄像头，避免峰值电流叠加引发欠压复位，也避免连网失败时白开镜头
  if (!abortAiFlag && currentJobId == myJob && WiFi.status() != WL_CONNECTED) {
    bool ok = connectBestWifi(true, myJob);
    if (!ok && !abortAiFlag && currentJobId == myJob && currentMode == MODE_AI_WORK) {
      pendingAdminFallback = true;
    }
  }
  if (!abortAiFlag && currentJobId == myJob && WiFi.status() == WL_CONNECTED) {
    initCamera();
    if (!abortAiFlag && currentJobId == myJob && currentMode == MODE_AI_WORK) {
      touchActivity();
      onDisplayShowStatus("AI模式就绪：单击BOOT防抖拍照 | 双击0延迟秒切计算器 | 长按2.5s进后台");
    }
  }

  wifiConnecting = false;
  wifiTaskHandle = nullptr;
  vTaskDelete(nullptr);
}

// 非阻塞安全读取 HTTP 行（每 5ms 喂狗并检查中断/超时，杜绝 readStringUntil 触发 WDT）
static bool readHttpLineSafe(Client* net, String& outLine, unsigned long startMs, unsigned long limitMs,
                             bool allowAbort, uint32_t expectedJob, bool& cancelled) {
  outLine = "";
  outLine.reserve(128);
  cancelled = false;
  unsigned long lastBeat = startMs;

  while (millis() - startMs < limitMs) {
    if (allowAbort && (abortAiFlag || currentJobId != expectedJob)) {
      cancelled = true;
      return false;
    }
    feedWdtSafe();
    if (net->available() > 0) {
      int ch = net->read();
      if (ch < 0) continue;
      if (ch == '\n') return true;
      if (outLine.length() < 2048) outLine += (char)ch;
    } else if (!net->connected()) {
      return outLine.length() > 0;
    } else {
      if (allowAbort && (millis() - lastBeat >= 2000)) {
        lastBeat = millis();
        int sec = (int)((millis() - startMs) / 1000UL);
        String tip = "AI 思考中 " + String(sec) + "s...（随时双击 BOOT 秒切计算器）";
        onDisplayShowStatus(tip.c_str());
      }
      delay(5);
    }
  }
  return false;
}

// ==================== 通用 HTTPS/HTTP 请求（PSRAM 缓冲 + 非阻塞防看门狗） ====================
static bool httpRequestRaw(const String& method, const String& url, const String& apiKey,
                           const char* body, size_t payloadLen, int timeoutSec,
                           String& outStatusLine, char** outBuf, size_t* outLen, String& outErr,
                           bool allowAbort, uint32_t expectedJob, size_t maxRespBytes = 32768) {
  *outBuf = nullptr;
  *outLen = 0;

  auto isCancelled = [&]() -> bool {
    return allowAbort && (abortAiFlag || currentJobId != expectedJob);
  };

  if (isCancelled()) { outErr = "已中断"; return false; }
  if (WiFi.status() != WL_CONNECTED) { outErr = "未连接 Wi-Fi"; return false; }
  if (url.length() < 8 || apiKey.length() < 4) { outErr = "请先填写 API URL 和 API Key"; return false; }

  int safeTimeoutSec = constrain(timeoutSec, 10, 120);
  unsigned long totalLimitMs = (unsigned long)safeTimeoutSec * 1000UL;

  bool isHttps = true;
  String hostPort, host, path;
  int port = 443;
  parseUrl(url, isHttps, hostPort, host, port, path);
  if (host.length() == 0) {
    outErr = "API URL 格式无效";
    return false;
  }

  // 按需堆分配实际用到的客户端，避免栈上同时驻留 WiFiClient 和 WiFiClientSecure 压爆 Core 1 栈
  WiFiClient*       plainClient = isHttps ? nullptr : new WiFiClient();
  WiFiClientSecure* tlsClient   = isHttps ? new WiFiClientSecure() : nullptr;
  Client* net = isHttps ? static_cast<Client*>(tlsClient) : static_cast<Client*>(plainClient);
  auto cleanupNet = [&]() {
    if (net) { net->stop(); net = nullptr; }
    delete plainClient; plainClient = nullptr;
    delete tlsClient;   tlsClient   = nullptr;
  };
  if (!net) {
    outErr = "网络客户端内存不足";
    return false;
  }
  if (isHttps) {
    tlsClient->setInsecure(); // 开源自托管中转站兼容模式；商用时替换为 setCACert(ROOT_CA)
    tlsClient->setTimeout(safeTimeoutSec);
    tlsClient->setHandshakeTimeout(10); // 控制在看门狗阈值内
  } else {
    plainClient->setTimeout((unsigned long)safeTimeoutSec * 1000UL); // Stream::setTimeout 单位是毫秒
  }

  feedWdtSafe();
  if (!net->connect(host.c_str(), port)) {
    cleanupNet();
    outErr = "无法连接服务器 " + hostPort;
    return false;
  }
  if (isCancelled()) { cleanupNet(); outErr = "已中断"; return false; }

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
    cleanupNet();
    outErr = "请求头发送失败";
    return false;
  }

  if (payloadLen > 0 && body != nullptr) {
    size_t sent = 0;
    while (sent < payloadLen) {
      if (isCancelled()) { cleanupNet(); outErr = "已中断"; return false; }
      feedWdtSafe();
      size_t chunk = payloadLen - sent;
      if (chunk > 1024) chunk = 1024;
      size_t w = net->write((const uint8_t*)(body + sent), chunk);
      if (w == 0) { cleanupNet(); outErr = "上传中断"; return false; }
      sent += w;
      delay(2);
    }
  }
  net->flush();

  unsigned long waitStart = millis();
  bool cancelled = false;
  if (!readHttpLineSafe(net, outStatusLine, waitStart, totalLimitMs, allowAbort, expectedJob, cancelled)) {
    cleanupNet();
    outErr = cancelled ? "已中断" : "等待服务器超时";
    return false;
  }
  outStatusLine.trim();

  bool isChunked = false;
  bool headersDone = false;
  long contentLength = -1;
  while (millis() - waitStart < totalLimitMs) {
    String line;
    if (!readHttpLineSafe(net, line, waitStart, totalLimitMs, allowAbort, expectedJob, cancelled)) {
      cleanupNet();
      outErr = cancelled ? "已中断" : "读取响应头超时";
      return false;
    }
    if (line == "\r" || line.length() == 0) {
      headersDone = true;
      break;
    }
    String lower = line;
    lower.toLowerCase();
    if (lower.startsWith("transfer-encoding:") && lower.indexOf("chunked") >= 0) {
      isChunked = true;
    } else if (lower.startsWith("content-length:")) {
      String val = lower.substring(15);
      val.trim();
      bool allDigits = (val.length() > 0 && val.length() <= 9);
      for (size_t k = 0; k < val.length() && allDigits; k++) {
        if (val[k] < '0' || val[k] > '9') allDigits = false;
      }
      if (allDigits) {
        contentLength = val.toInt();
      }
    }
  }
  if (!headersDone) {
    cleanupNet();
    outErr = "读取响应头超时";
    return false;
  }
  if (isChunked) {
    contentLength = -1; // RFC 9112：同时存在 Transfer-Encoding: chunked 与 Content-Length 时忽略后者
  }

  char* rawBuf = (char*)ps_malloc(maxRespBytes + 1);
  if (!rawBuf && maxRespBytes <= 16384) {
    rawBuf = (char*)malloc(maxRespBytes + 1);
  }
  if (!rawBuf) {
    cleanupNet();
    outErr = "响应缓冲内存不足";
    return false;
  }

  size_t rawLen = 0;
  rawBuf[0] = '\0';
  unsigned long bodyStart    = millis();
  unsigned long lastDataMs   = bodyStart;
  unsigned long lastBeat     = bodyStart;
  unsigned long bodyHardCap  = totalLimitMs + 30000UL;
  bool          bodyTimedOut = false;

  while (rawLen < maxRespBytes && !(contentLength == 0)) {
    unsigned long now = millis();
    if (now - lastDataMs >= totalLimitMs || now - bodyStart >= bodyHardCap) {
      bodyTimedOut = true;
      break;
    }
    if (isCancelled()) { free(rawBuf); cleanupNet(); outErr = "已中断"; return false; }
    feedWdtSafe();

    int avail = net->available();
    if (avail > 0) {
      size_t remain = maxRespBytes - rawLen;
      size_t toRead = (size_t)avail;
      if (toRead > 1024) toRead = 1024;
      if (toRead > remain) toRead = remain;
      int n = net->read((uint8_t*)(rawBuf + rawLen), toRead);
      if (n > 0) {
        rawLen += (size_t)n;
        rawBuf[rawLen] = '\0';
        lastDataMs = millis();
        if (contentLength >= 0 && rawLen >= (size_t)contentLength) break;
        if (isChunked && isChunkedComplete(rawBuf, rawLen)) break;
      }
    } else {
      if (!net->connected()) break;
      if (rawLen == 0 && allowAbort && (millis() - lastBeat >= 2000)) {
        lastBeat = millis();
        int sec = (int)((millis() - waitStart) / 1000UL);
        String tip = "AI 思考中 " + String(sec) + "s...（随时双击 BOOT 秒切计算器）";
        onDisplayShowStatus(tip.c_str());
      }
      delay(10);
    }
  }
  cleanupNet();

  if (bodyTimedOut && rawLen == 0) {
    free(rawBuf);
    outErr = "等待响应正文超时";
    return false;
  }

  if (isChunked && rawLen > 0) {
    rawLen = decodeChunkedInPlace(rawBuf, rawLen);
  }
  rawBuf[rawLen] = '\0';
  *outBuf = rawBuf;
  *outLen = rawLen;
  return true;
}

static bool postToAI(const String& url, const String& apiKey, const char* body, size_t payloadLen,
                     int timeoutSec, bool hideThink,
                     String& outAnswer, String& outStatus, bool allowAbort, uint32_t expectedJob,
                     int* outHttpCode = nullptr) {
  if (outHttpCode) *outHttpCode = 0;
  unsigned long t0 = millis();
  String statusLine, err;
  char* respBuf = nullptr;
  size_t respLen = 0;
  if (!httpRequestRaw("POST", url, apiKey, body, payloadLen, timeoutSec, statusLine, &respBuf, &respLen, err, allowAbort, expectedJob, 65536)) {
    outStatus = err;
    return false;
  }
  int httpCode = parseHttpStatusCode(statusLine);
  if (outHttpCode) *outHttpCode = httpCode;
  float sec = (millis() - t0) / 1000.0f;
  outStatus = statusLine + " (" + String(sec, 1) + "s)";
  outAnswer = extractAnswer(respBuf, respLen, hideThink);
  if (outAnswer.length() == 0 && respLen > 0) {
    size_t showLen = respLen > 400 ? 400 : respLen;
    outAnswer = "";
    outAnswer.reserve(showLen + 1);
    outAnswer.concat(respBuf, showLen);
  }
  free(respBuf);
  return (httpCode >= 200 && httpCode < 300);
}

// 一键从 OpenAI 兼容 /v1/models 自动获取模型列表（PSRAM 支持最大 128KB 响应与 120 个模型）
static bool fetchModelsFromApi(const String& chatUrl, const String& apiKey, int timeoutSec,
                               String& outModelsJson, String& outErr) {
  String modelsUrl = deriveModelsUrl(chatUrl);
  String statusLine;
  char* respBuf = nullptr;
  size_t respLen = 0;
  if (!httpRequestRaw("GET", modelsUrl, apiKey, nullptr, 0, timeoutSec, statusLine, &respBuf, &respLen, outErr, false, currentJobId, 131072)) {
    return false;
  }
  int httpCode = parseHttpStatusCode(statusLine);
  if (httpCode < 200 || httpCode >= 300) {
    size_t showLen = respLen > 120 ? 120 : respLen;
    String snippet;
    snippet.reserve(showLen + 1);
    snippet.concat(respBuf, showLen);
    outErr = statusLine + " | " + snippet;
    free(respBuf);
    return false;
  }

  int count = 0;
  bool ok = extractModelsJsonFromBuffer(respBuf, respLen, outModelsJson, count);
  free(respBuf);
  if (!ok) {
    outErr = "接口返回200但未解析到模型列表（请手动填写模型名）";
    return false;
  }
  logEvent("自动获取模型成功，共 " + String(count) + " 个");
  return true;
}

// ==================== Core 0 后台异步拍照解题任务 ====================
static void aiWorkerTask(void* param) {
  uint32_t myJob = (uint32_t)(uintptr_t)param;
  AiJobSnapshot snap = snapshotAiJobConfig(); // 一次性按值拷贝，避免跨核读写 cfg 竞态

  if (snap.api.url.length() < 8 || snap.api.key.length() < 4 || snap.api.model.length() == 0) {
    logEvent("请先在后台填写完整的 API URL、Key 和模型名称");
    aiBusy = false; aiTaskHandle = nullptr; vTaskDelete(nullptr); return;
  }

  // 先连 Wi-Fi 再启摄像头，降低峰值电流压降风险
  if (WiFi.status() != WL_CONNECTED) {
    if (!connectBestWifi(true, myJob)) {
      aiBusy = false; aiTaskHandle = nullptr; vTaskDelete(nullptr); return;
    }
  }
  if (abortAiFlag || currentJobId != myJob) {
    aiBusy = false; aiTaskHandle = nullptr; vTaskDelete(nullptr); return;
  }
  if (!cameraReady && !initCamera()) {
    aiBusy = false; aiTaskHandle = nullptr; vTaskDelete(nullptr); return;
  }

  logEvent("开始防抖拍照...");
  onDisplayShowStatus("正在防抖拍照...");
  uint8_t* jpegBuf = nullptr;
  size_t   jpegLen = 0;
  if (!captureBestJpegToPsram(&jpegBuf, &jpegLen, myJob, snap.antiShake)) {
    if (!abortAiFlag && currentJobId == myJob) logEvent("拍照失败");
    aiBusy = false; aiTaskHandle = nullptr; vTaskDelete(nullptr); return;
  }

  String tokParam   = (snap.unlimitedTokens || snap.maxTokens <= 0) ? "" : (",\"max_tokens\":" + String(snap.maxTokens));
  String thinkParam = snap.noCloudThink ? ",\"enable_thinking\":false" : "";
  String prefix =
    String("{\"model\":\"") + jsonEscape(snap.api.model) + "\"" +
    tokParam + thinkParam +
    ",\"messages\":[{\"role\":\"user\",\"content\":["
    "{\"type\":\"text\",\"text\":\"" + jsonEscape(snap.systemPrompt) + "\"},"
    "{\"type\":\"image_url\",\"image_url\":{\"url\":\"data:image/jpeg;base64,";
  String suffix = snap.imgHighDetail ? "\",\"detail\":\"high\"}}]}]}" : "\"}}]}]}";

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
    logEvent("上传 " + String((unsigned)payloadLen) + "B -> " + snap.api.model);
    onDisplayShowStatus("已上传，等待 AI 思考...");
    String answer, status;
    int httpCode = 0;
    bool ok = postToAI(snap.api.url, snap.api.key, body, payloadLen, snap.timeoutSec, snap.hideThink,
                       answer, status, true, myJob, &httpCode);

    // 仅对瞬态网络中断 / 429 限流 / 5xx 网关波动复用已有 PSRAM 请求体自动重试 1 次
    if (!ok && !abortAiFlag && currentJobId == myJob && currentMode == MODE_AI_WORK &&
        (httpCode == 0 || httpCode == 429 || httpCode >= 500)) {
      logEvent("首次请求失败(" + status + ")，正在自动重试 1 次...");
      onDisplayShowStatus("网络波动，正在自动重试...");
      for (int i = 0; i < 16; i++) {
        if (abortAiFlag || currentJobId != myJob || currentMode != MODE_AI_WORK) break;
        feedWdtSafe();
        delay(50);
      }
      if (!abortAiFlag && currentJobId == myJob && currentMode == MODE_AI_WORK) {
        if (WiFi.status() != WL_CONNECTED) {
          connectBestWifi(true, myJob);
        }
        if (!abortAiFlag && currentJobId == myJob && currentMode == MODE_AI_WORK &&
            WiFi.status() == WL_CONNECTED) {
          answer = "";
          status = "";
          httpCode = 0;
          ok = postToAI(snap.api.url, snap.api.key, body, payloadLen, snap.timeoutSec, snap.hideThink,
                        answer, status, true, myJob, &httpCode);
        }
      }
    }

    if (!abortAiFlag && currentJobId == myJob && currentMode == MODE_AI_WORK) {
      touchActivity();
      logEvent("AI 返回: " + status);
      Serial.println("========== AI 回答 ==========");
      Serial.println(answer);
      Serial.println("=============================");
      if (ok) {
        pushHistory(answer);
        onDisplayShowAnswer(answer);
      }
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
