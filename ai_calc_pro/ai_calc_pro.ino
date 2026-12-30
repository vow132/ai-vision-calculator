/*
 * AI 全科科学计算器 v3.0（开源多文件完整版）
 * Arduino IDE 设置：
 *   - Board: ESP32S3 Dev Module
 *   - Port: COM6 (USB-Serial/JTAG)
 *   - USB CDC On Boot: Enabled
 *   - Flash Size: 16MB (128Mb)
 *   - Partition Scheme: 16M Flash (3MB APP/9.9MB FATFS)
 *   - PSRAM: OPI PSRAM
 *   - Upload Speed: 115200
 */

#include "config.h"
#include "storage.h"
#include "battery.h"
#include "camera_hal.h"
#include "net_ai.h"
#include "calc_engine.h"
#include "admin_portal.h"

#ifdef SET_LOOP_TASK_STACK_SIZE
SET_LOOP_TASK_STACK_SIZE(16 * 1024); // Core 1 后台测试/拉取模型执行 TLS 握手，8KB 默认栈不足
#endif

// ==================== 显示钩子实现（后续接 2.13 寸墨水屏直接替换这里） ====================
void onDisplayShowCalcZero(const char* reason) {
  BatteryStatus bat = readBatteryStatus();
  Serial.printf("[显示钩子] 墨水屏刷回 \"0.\" (%s) | 电量: %s\n",
                reason, formatBatteryText(bat).c_str());
}

void onDisplayShowStatus(const char* msg) {
  Serial.printf("[显示钩子] %s\n", msg);
}

// ==================== 硬件看门狗初始化（兼容 ESP32 Core 3.x / 4.x） ====================
static void initWatchdog() {
#if ESP_IDF_VERSION_MAJOR >= 5
  esp_task_wdt_config_t wdtCfg = {};
  wdtCfg.timeout_ms     = 30000;
  wdtCfg.idle_core_mask = 0;
  wdtCfg.trigger_panic  = true;
  if (esp_task_wdt_init(&wdtCfg) == ESP_ERR_INVALID_STATE) {
    esp_task_wdt_reconfigure(&wdtCfg);
  }
#else
  esp_task_wdt_init(30, true);
#endif
  if (esp_task_wdt_status(nullptr) != ESP_OK) {
    esp_task_wdt_add(nullptr);
  }
}

// ==================== 三大核心模式切换（全链路 0 延迟秒切） ====================
static void enterCalcModeInstant(const char* reason) {
  unsigned long t0 = micros();
  currentJobId++;
  abortAiFlag          = true;
  needWifiReconnect    = false;
  pendingAdminFallback = false;
  currentMode          = MODE_CALC;
  calcClear();
  touchActivity();

  // 最优先刷新伪装画面，绝不等待射频或后台服务清理
  onDisplayShowCalcZero(reason);

  stopAdminServer();
  WiFi.softAPdisconnect(true);
  pendingWifiOff = true;
  if (!aiBusy && !wifiConnecting) {
    WiFi.disconnect(false);
    WiFi.mode(WIFI_OFF);
    pendingWifiOff = false;
  }

  logEvent("秒切回普通计算器 (" + String((micros() - t0) / 1000.0f, 2) + "ms): " + reason);
}

static void enterAdminPortal() {
  currentJobId++;
  abortAiFlag          = true;
  needWifiReconnect    = false;
  pendingAdminFallback = false;
  pendingWifiOff       = false;
  currentMode          = MODE_ADMIN_PORTAL;
  touchActivity();

  startAdminServer();
  bool locked = lockCfg();
  String apName = cfg.apSsid;
  unlockCfg(locked);
  logEvent("已进入管理后台热点: " + apName + " (自动弹窗 / 192.168.4.1)");
}

static void enterAIWorkMode() {
  unsigned long t0 = micros();
  currentJobId++;
  abortAiFlag          = false;
  pendingAdminFallback = false;
  pendingWifiOff       = false;
  currentMode          = MODE_AI_WORK;
  needWifiReconnect    = true;
  touchActivity();

  stopAdminServer();
  WiFi.softAPdisconnect(true);

  logEvent("切入 AI 全科模式 (" + String((micros() - t0) / 1000.0f, 2) + "ms)");
}

// ==================== 按键事件检测（单击 / 双击 / 长按 / 开机长按8s恢复出厂） ====================
static unsigned long lastClickReleaseMs = 0;
static bool          waitingSecondClick = false;

static void handleSingleClick() {
  touchActivity();
  if (currentMode == MODE_AI_WORK) {
    triggerAsyncCapture();
  } else if (currentMode == MODE_CALC) {
    BatteryStatus bat = readBatteryStatus();
    Serial.printf("[计算器伪装中] 电量: %s | 双击 BOOT 切 AI | 长按 2.5s 进后台\n",
                  formatBatteryText(bat).c_str());
  }
}

static void handleDoubleClick() {
  touchActivity();
  if (currentMode == MODE_CALC) enterAIWorkMode();
  else enterCalcModeInstant("用户双击秒切");
}

static void handleLongPress() {
  touchActivity();
  if (currentMode == MODE_ADMIN_PORTAL) enterCalcModeInstant("长按退出后台");
  else enterAdminPortal();
}

static void pollBootButton() {
  if (digitalRead(BOOT_BTN_PIN) == LOW) {
    unsigned long pressStart = millis();
    delay(30);
    if (digitalRead(BOOT_BTN_PIN) == LOW) {
      bool longTriggered = false;
      while (digitalRead(BOOT_BTN_PIN) == LOW) {
        feedWdtSafe();
        if (!longTriggered && (millis() - pressStart >= 2500)) {
          longTriggered = true;
          waitingSecondClick = false;
          handleLongPress();
        }
        if (currentMode == MODE_ADMIN_PORTAL) serviceAdminServer();
        delay(10);
      }
      if (!longTriggered) {
        unsigned long now = millis();
        if (waitingSecondClick && (now - lastClickReleaseMs <= 380)) {
          waitingSecondClick = false;
          handleDoubleClick();
        } else {
          waitingSecondClick = true;
          lastClickReleaseMs = now;
        }
      }
    }
  }
  if (waitingSecondClick && (millis() - lastClickReleaseMs > 380)) {
    waitingSecondClick = false;
    handleSingleClick();
  }
}

// ==================== 后台调度、90秒自动伪装休眠与安全断电回收 ====================
static void checkAutoDisguiseAndPower() {
  if (currentMode == MODE_AI_WORK && needWifiReconnect && !wifiConnecting && !aiBusy) {
    needWifiReconnect = false;
    wifiConnecting = true;
    uint32_t myJob = currentJobId;
    if (xTaskCreatePinnedToCore(wifiConnectWorker, "wifi_conn", 8192, (void*)(uintptr_t)myJob, 1, &wifiTaskHandle, 0) != pdPASS) {
      wifiConnecting = false;
      wifiTaskHandle = nullptr;
      logEvent("后台连网任务创建失败");
    }
  }

  if (currentMode == MODE_CALC && !aiBusy && !wifiConnecting) {
    if (cameraReady) {
      deinitCameraSafe();
    }
    if (pendingWifiOff) {
      WiFi.disconnect(false);
      WiFi.mode(WIFI_OFF);
      pendingWifiOff = false;
      logEvent("后台任务已退出，Wi-Fi 射频已安全关闭");
    }
  }

  if (pendingAdminFallback && currentMode == MODE_AI_WORK) {
    pendingAdminFallback = false;
    enterAdminPortal();
    return;
  }

  int sleepSec = snapshotSleepSec();
  if (sleepSec > 0) {
    unsigned long lastAct = lastActivityMs;
    unsigned long now = millis();
    long diff = (long)(now - lastAct);
    unsigned long idleMs = (diff > 0) ? (unsigned long)diff : 0UL;
    if (currentMode == MODE_AI_WORK && !aiBusy && !wifiConnecting) {
      if (idleMs >= (unsigned long)sleepSec * 1000UL) {
        enterCalcModeInstant("无操作自动伪装休眠");
      }
    } else if (currentMode == MODE_ADMIN_PORTAL) {
      unsigned long adminLimit = (unsigned long)max(sleepSec, 180) * 1000UL;
      if (idleMs >= adminLimit) {
        enterCalcModeInstant("管理后台长时间无操作自动退出");
      }
    }
  }
}

// ==================== 主入口 ====================
void setup() {
  Serial.begin(115200);
  pinMode(BOOT_BTN_PIN, INPUT_PULLUP);
  analogReadResolution(12);
  analogSetPinAttenuation(BAT_ADC_PIN, ADC_11db);

  histMutex = xSemaphoreCreateMutex();
  logMutex  = xSemaphoreCreateMutex();
  camMutex  = xSemaphoreCreateMutex();
  cfgMutex  = xSemaphoreCreateMutex();
  delay(1200);

  // 开机按住 BOOT 8 秒可强制恢复出厂设置
  if (digitalRead(BOOT_BTN_PIN) == LOW) {
    unsigned long t0 = millis();
    Serial.println("检测到 BOOT 按住：持续 8 秒将清空配置恢复出厂...");
    while (digitalRead(BOOT_BTN_PIN) == LOW) {
      if (millis() - t0 >= 8000) {
        factoryResetNVS();
        delay(300);
        ESP.restart();
      }
      delay(50);
    }
  }

  initWatchdog();
  Serial.println("\n===奶龙计算器===");
  loadConfig();
  touchActivity();
  enterCalcModeInstant("开机默认伪装");
}

// ==================== 普通计算器串口调试输入（接上实体键盘后由 MCP23017 直接调用同一套引擎） ====================
static String serialLineBuf = "";
static void pollSerialCalculator() {
  while (Serial.available()) {
    char c = (char)Serial.read();
    if (c == '\r') continue;
    if (c == '\n') {
      serialLineBuf.trim();
      if (serialLineBuf.length() > 0 && currentMode == MODE_CALC) {
        touchActivity();
        if (serialLineBuf.equalsIgnoreCase("AC") || serialLineBuf.equalsIgnoreCase("C")) {
          calcClear();
          Serial.println("[计算器] 0.");
        } else {
          String res = calcEvaluateExpr(serialLineBuf);
          Serial.printf("[计算器] %s = %s\n", serialLineBuf.c_str(), res.c_str());
        }
      }
      serialLineBuf = "";
    } else if (serialLineBuf.length() < 80) {
      serialLineBuf += c;
    }
  }
}

void loop() {
  feedWdtSafe();
  if (currentMode == MODE_ADMIN_PORTAL) {
    serviceAdminServer();
  }
  pollBootButton();
  if (currentMode == MODE_CALC) pollSerialCalculator();
  checkAutoDisguiseAndPower();
  delay(5);
}
