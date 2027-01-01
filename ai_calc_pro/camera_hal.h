#pragma once
#include <Arduino.h>
#include "esp_camera.h"
#include "config.h"
#include "storage.h"

static framesize_t lastAppliedFrameSize = (framesize_t)-1;
static bool        camPreviewDirty      = false;

static inline bool takeCamLock(TickType_t ticks) {
  if (!camMutex) return true; // setup 完成前单核兜底
  return xSemaphoreTake(camMutex, ticks) == pdTRUE;
}

static inline void giveCamLock() {
  if (camMutex) xSemaphoreGive(camMutex);
}

static framesize_t camResToFrameSize(int resIdx) {
  switch (resIdx) {
    case 1: return FRAMESIZE_SXGA; // 1280x1024
    case 2: return FRAMESIZE_UXGA; // 1600x1200
    case 3: return FRAMESIZE_QXGA; // 2048x1536 (OV3660 物理最高)
    default: return FRAMESIZE_XGA; // 1024x768
  }
}

// 调用方必须已持有 camMutex
static void applyCameraParamsLocked(const CamParamsSnapshot& p, bool forceFrameSize = false) {
  if (!cameraReady) return;
  sensor_t* s = esp_camera_sensor_get();
  if (!s) return;
  int r = constrain(p.camRes, 0, 3);
  framesize_t targetFs = camResToFrameSize(r);
  if (forceFrameSize || targetFs != lastAppliedFrameSize) {
    s->set_framesize(s, targetFs);
    lastAppliedFrameSize = targetFs;
  }
  s->set_quality(s, (r >= 3) ? 10 : CAM_JPEG_QUAL); // QXGA 用 quality=10 兼顾锐度与缓冲安全
  s->set_hmirror(s, p.hmirror ? 1 : 0);
  s->set_vflip(s, p.vflip ? 1 : 0);
  s->set_contrast(s, constrain(p.contrast, -2, 2));
  s->set_sharpness(s, constrain(p.sharpness, -2, 2));

  // 试卷色彩优化：0=标准彩色 | 1=低饱和试卷(降色噪省体积) | 2=纯黑白试卷(极致清晰度)
  int cm = constrain(p.camColorMode, 0, 2);
  if (s->set_special_effect) s->set_special_effect(s, (cm == 2) ? 2 : 0);
  if (s->set_saturation)     s->set_saturation(s, (cm == 1) ? -2 : 0);

  // 针对白纸黑字试卷专项优化：防过曝洗淡、按需提快门降手抖糊片、开启暗角与坏点校正
  s->set_ae_level(s, -1);
  s->set_aec2(s, 1);
  s->set_gainceiling(s, p.camFastShutter ? GAINCEILING_8X : GAINCEILING_4X);
  if (s->set_denoise) s->set_denoise(s, p.camFastShutter ? 2 : 0);
  s->set_lenc(s, 1);
  s->set_bpc(s, 1);
  s->set_wpc(s, 1);
  s->set_raw_gma(s, 1);
}

static void applyCameraParams() {
  CamParamsSnapshot p = snapshotCamParams();
  if (!takeCamLock(pdMS_TO_TICKS(1500))) return;
  if (cameraReady) {
    applyCameraParamsLocked(p);
    camPreviewDirty = false;
  }
  giveCamLock();
}

// 调用方必须已持有 camMutex
static bool initCameraLocked() {
  if (cameraReady) return true;
  camera_config_t config = {};
  config.ledc_channel = LEDC_CHANNEL_0;
  config.ledc_timer   = LEDC_TIMER_0;
  config.pin_d0       = Y2_GPIO_NUM;
  config.pin_d1       = Y3_GPIO_NUM;
  config.pin_d2       = Y4_GPIO_NUM;
  config.pin_d3       = Y5_GPIO_NUM;
  config.pin_d4       = Y6_GPIO_NUM;
  config.pin_d5       = Y7_GPIO_NUM;
  config.pin_d6       = Y8_GPIO_NUM;
  config.pin_d7       = Y9_GPIO_NUM;
  config.pin_xclk     = XCLK_GPIO_NUM;
  config.pin_pclk     = PCLK_GPIO_NUM;
  config.pin_vsync    = VSYNC_GPIO_NUM;
  config.pin_href     = HREF_GPIO_NUM;
  config.pin_sccb_sda = SIOD_GPIO_NUM;
  config.pin_sccb_scl = SIOC_GPIO_NUM;
  config.pin_pwdn     = PWDN_GPIO_NUM;
  config.pin_reset    = RESET_GPIO_NUM;
  config.xclk_freq_hz = CAM_XCLK_HZ;
  config.pixel_format = PIXFORMAT_JPEG;
  config.frame_size   = CAM_MAX_FRAME; // 按最高档在 8MB PSRAM 分配缓冲，运行中随时无重启切分辨率
  config.jpeg_quality = CAM_JPEG_QUAL;
  config.fb_count     = 1;
  config.fb_location  = CAMERA_FB_IN_PSRAM;
  config.grab_mode    = CAMERA_GRAB_WHEN_EMPTY;

  if (esp_camera_init(&config) != ESP_OK) {
    logEvent("摄像头初始化失败");
    return false;
  }
  cameraReady          = true;
  lastAppliedFrameSize = (framesize_t)-1;
  camPreviewDirty      = false;
  applyCameraParamsLocked(snapshotCamParams(), true);
  // 预热丢弃 3 帧，让 OV3660 的自动曝光和白平衡在拍照前提前收敛稳定
  for (int i = 0; i < 3; i++) {
    camera_fb_t* warm = esp_camera_fb_get();
    if (warm) esp_camera_fb_return(warm);
    feedWdtSafe();
    delay(50);
  }
  logEvent("摄像头初始化并曝光预热完成");
  return true;
}

static bool initCamera() {
  if (!takeCamLock(pdMS_TO_TICKS(3000))) return false;
  bool ok = initCameraLocked();
  giveCamLock();
  return ok;
}

static void deinitCameraSafe() {
  if (!takeCamLock(pdMS_TO_TICKS(3000))) return;
  if (cameraReady) {
    esp_camera_deinit();
    cameraReady          = false;
    lastAppliedFrameSize = (framesize_t)-1;
    camPreviewDirty      = false;
    logEvent("摄像头已断电释放");
  }
  giveCamLock();
}

// 防抖三帧抓拍：按快门后稳住 350ms，丢弃 2 帧旧缓冲，连拍 3 帧并择优保留 JPEG 字节更大/更清晰的那张
static bool captureBestJpegToPsram(uint8_t** outBuf, size_t* outLen, uint32_t myJob, bool antiShake) {
  *outBuf = nullptr;
  *outLen = 0;

  if (antiShake) {
    for (int i = 0; i < 7; i++) {
      if (abortAiFlag || currentJobId != myJob) return false;
      feedWdtSafe();
      delay(50);
    }
  }

  if (!takeCamLock(pdMS_TO_TICKS(3000))) return false;
  if (!cameraReady || abortAiFlag || currentJobId != myJob) {
    giveCamLock();
    return false;
  }

  // 若后台曾用未保存参数做过实时预览，正式拍照前先恢复已保存配置
  if (camPreviewDirty) {
    applyCameraParamsLocked(snapshotCamParams());
    camPreviewDirty = false;
  }

  // 丢弃 2 帧陈旧缓存，让白纸高反差场景下自动曝光更稳
  for (int i = 0; i < 2; i++) {
    if (abortAiFlag || currentJobId != myJob) {
      giveCamLock();
      return false;
    }
    camera_fb_t* stale = esp_camera_fb_get();
    if (stale) esp_camera_fb_return(stale);
    feedWdtSafe();
    delay(40);
  }

  int totalShots = antiShake ? 3 : 1;
  uint8_t* bestBuf = nullptr;
  size_t   bestLen = 0;
  int      bestIdx = 0;
  size_t   shotLens[3] = { 0, 0, 0 };

  for (int shot = 0; shot < totalShots; shot++) {
    if (abortAiFlag || currentJobId != myJob) {
      giveCamLock();
      if (bestBuf) free(bestBuf);
      return false;
    }
    feedWdtSafe();
    if (shot > 0) delay(50);

    camera_fb_t* fb = esp_camera_fb_get();
    if (!fb || fb->len == 0) {
      if (fb) esp_camera_fb_return(fb);
      continue;
    }
    size_t curLen = fb->len;
    shotLens[shot] = curLen;

    if (!bestBuf || curLen > bestLen) {
      uint8_t* newBuf = (uint8_t*)ps_malloc(curLen);
      if (newBuf) {
        memcpy(newBuf, fb->buf, curLen);
        esp_camera_fb_return(fb);
        if (bestBuf) free(bestBuf);
        bestBuf = newBuf;
        bestLen = curLen;
        bestIdx = shot + 1;
        continue;
      }
    }
    esp_camera_fb_return(fb);
  }

  giveCamLock();

  if (!bestBuf || bestLen == 0) {
    if (bestBuf) free(bestBuf);
    return false;
  }

  if (antiShake) {
    logEvent("防抖三帧：选用帧" + String(bestIdx) + " (" + String((unsigned)bestLen) + "B | 对比 " +
             String((unsigned)shotLens[0]) + "/" + String((unsigned)shotLens[1]) + "/" +
             String((unsigned)shotLens[2]) + "B)");
  }
  *outBuf = bestBuf;
  *outLen = bestLen;
  return true;
}

// 后台实时预览抓拍：使用局部参数副本，绝不篡改全局 cfg，拷贝完成后立即释放 camMutex
static bool capturePreviewJpegToPsram(const CamParamsSnapshot& previewParams,
                                      uint8_t** outBuf, size_t* outLen, String& outErr) {
  *outBuf = nullptr;
  *outLen = 0;

  if (!takeCamLock(pdMS_TO_TICKS(1500))) {
    outErr = "摄像头正忙，请稍后再试";
    return false;
  }
  if (!cameraReady && !initCameraLocked()) {
    giveCamLock();
    outErr = "Camera init failed";
    return false;
  }

  applyCameraParamsLocked(previewParams);
  camPreviewDirty = true;

  for (int i = 0; i < 2; i++) {
    camera_fb_t* stale = esp_camera_fb_get();
    if (stale) esp_camera_fb_return(stale);
    feedWdtSafe();
    delay(60);
  }

  camera_fb_t* fb = esp_camera_fb_get();
  if (!fb || fb->len == 0) {
    if (fb) esp_camera_fb_return(fb);
    giveCamLock();
    outErr = "Capture failed";
    return false;
  }

  size_t len = fb->len;
  uint8_t* buf = (uint8_t*)ps_malloc(len);
  if (!buf) {
    esp_camera_fb_return(fb);
    giveCamLock();
    outErr = "PSRAM alloc failed";
    return false;
  }
  memcpy(buf, fb->buf, len);
  esp_camera_fb_return(fb);
  giveCamLock();

  *outBuf = buf;
  *outLen = len;
  return true;
}
