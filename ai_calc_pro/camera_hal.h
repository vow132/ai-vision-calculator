#pragma once
#include <Arduino.h>
#include "esp_camera.h"
#include "config.h"
#include "storage.h"

static framesize_t camResToFrameSize(int resIdx) {
  switch (resIdx) {
    case 1: return FRAMESIZE_SXGA; // 1280x1024
    case 2: return FRAMESIZE_UXGA; // 1600x1200
    case 3: return FRAMESIZE_QXGA; // 2048x1536 (OV3660 物理最高)
    default: return FRAMESIZE_XGA; // 1024x768
  }
}

static void applyCameraParams() {
  if (!cameraReady) return;
  sensor_t* s = esp_camera_sensor_get();
  if (!s) return;
  int r = constrain(cfg.camRes, 0, 3);
  s->set_framesize(s, camResToFrameSize(r));
  s->set_quality(s, (r >= 3) ? 10 : CAM_JPEG_QUAL); // QXGA 用 quality=10 兼顾锐度与缓冲安全
  s->set_hmirror(s, cfg.hmirror ? 1 : 0);
  s->set_vflip(s, cfg.vflip ? 1 : 0);
  s->set_contrast(s, cfg.contrast);
  s->set_sharpness(s, cfg.sharpness);
  // 针对白纸黑字试卷专项优化：防过曝洗淡、抑制暗光噪点、开启暗角与坏点校正
  s->set_ae_level(s, -1);
  s->set_aec2(s, 1);
  s->set_gainceiling(s, GAINCEILING_4X);
  s->set_lenc(s, 1);
  s->set_bpc(s, 1);
  s->set_wpc(s, 1);
  s->set_raw_gma(s, 1);
}

static bool initCamera() {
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
  cameraReady = true;
  applyCameraParams();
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

static void deinitCameraSafe() {
  if (!cameraReady) return;
  esp_camera_deinit();
  cameraReady = false;
  logEvent("摄像头已断电释放");
}

// 防抖双帧抓拍：按快门后稳住 350ms，连拍 2 帧并择优保留 JPEG 字节更大/更清晰的那张
static bool captureBestJpegToPsram(uint8_t** outBuf, size_t* outLen, uint32_t myJob) {
  *outBuf = nullptr;
  *outLen = 0;

  if (cfg.antiShake) {
    for (int i = 0; i < 7; i++) {
      if (abortAiFlag || currentJobId != myJob) return false;
      delay(50);
    }
  }

  camera_fb_t* stale = esp_camera_fb_get();
  if (stale) esp_camera_fb_return(stale);
  if (abortAiFlag || currentJobId != myJob) return false;
  delay(60);

  camera_fb_t* fb1 = esp_camera_fb_get();
  if (!fb1) return false;
  size_t len1 = fb1->len;
  uint8_t* buf1 = (uint8_t*)ps_malloc(len1);
  if (!buf1) {
    esp_camera_fb_return(fb1);
    return false;
  }
  memcpy(buf1, fb1->buf, len1);
  esp_camera_fb_return(fb1);

  if (!cfg.antiShake) {
    *outBuf = buf1;
    *outLen = len1;
    return true;
  }

  if (abortAiFlag || currentJobId != myJob) { free(buf1); return false; }
  delay(80);
  camera_fb_t* fb2 = esp_camera_fb_get();
  if (!fb2) {
    *outBuf = buf1;
    *outLen = len1;
    return true;
  }

  if (fb2->len > len1) {
    uint8_t* buf2 = (uint8_t*)ps_malloc(fb2->len);
    if (buf2) {
      memcpy(buf2, fb2->buf, fb2->len);
      size_t len2 = fb2->len;
      esp_camera_fb_return(fb2);
      free(buf1);
      logEvent("防抖双帧：选用帧2 (" + String((unsigned)len2) + "B > " + String((unsigned)len1) + "B)");
      *outBuf = buf2;
      *outLen = len2;
      return true;
    }
  }

  logEvent("防抖双帧：选用帧1 (" + String((unsigned)len1) + "B >= " + String((unsigned)fb2->len) + "B)");
  esp_camera_fb_return(fb2);
  *outBuf = buf1;
  *outLen = len1;
  return true;
}
