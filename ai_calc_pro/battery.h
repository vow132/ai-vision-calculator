#pragma once
#include <Arduino.h>
#include "config.h"
#include "storage.h"

static bool          batProbeDone   = false;
static bool          batPinFloating = false;
static unsigned long lastBatProbeMs = 0;

static BatteryStatus readBatteryStatus(bool forceProbe = false) {
  BatteryStatus st = { false, 0.0f, -1 };

  bool needProbe = !batProbeDone || forceProbe ||
                   (batPinFloating && (millis() - lastBatProbeMs >= 60000UL));
  if (needProbe) {
    // 短脉冲上下拉悬空探测：真悬空引脚会大幅摆动（2500~3100mV），接 100k/100k 分压则摆动很小
    pinMode(BAT_ADC_PIN, INPUT_PULLDOWN);
    delayMicroseconds(500);
    pinMode(BAT_ADC_PIN, INPUT);
    analogSetPinAttenuation(BAT_ADC_PIN, ADC_11db);
    uint32_t mvLow = analogReadMilliVolts(BAT_ADC_PIN);

    pinMode(BAT_ADC_PIN, INPUT_PULLUP);
    delayMicroseconds(500);
    pinMode(BAT_ADC_PIN, INPUT);
    analogSetPinAttenuation(BAT_ADC_PIN, ADC_11db);
    uint32_t mvHigh = analogReadMilliVolts(BAT_ADC_PIN);

    int swing = abs((int)mvHigh - (int)mvLow);
    batProbeDone   = true;
    lastBatProbeMs = millis();
    batPinFloating = (swing > 900);
    if (batPinFloating) {
      return st;
    }
    if (swing > 100) {
      delay(15); // 若并了滤波电容，等待 RC 回稳
    }
  } else if (batPinFloating) {
    return st;
  }

  uint32_t mvSum = 0;
  for (int i = 0; i < 8; i++) {
    mvSum += analogReadMilliVolts(BAT_ADC_PIN);
    delayMicroseconds(200);
  }
  float vBat = (mvSum / 8.0f / 1000.0f) * snapshotBatDivider();

  // 超出正常 1S 锂电池电压区间视为悬空（未焊分压电阻）
  if (vBat < 2.60f || vBat > 4.55f) {
    return st;
  }

  st.connected = true;
  st.voltage   = vBat;

  static const float vTable[11] = {
    3.30f, 3.55f, 3.65f, 3.70f, 3.75f, 3.79f, 3.85f, 3.92f, 4.00f, 4.10f, 4.20f
  };
  static const int pTable[11] = {
    0, 10, 20, 30, 40, 50, 60, 70, 80, 90, 100
  };

  if (vBat <= vTable[0]) {
    st.percent = 0;
  } else if (vBat >= vTable[10]) {
    st.percent = 100;
  } else {
    for (int i = 0; i < 10; i++) {
      if (vBat >= vTable[i] && vBat <= vTable[i + 1]) {
        float ratio = (vBat - vTable[i]) / (vTable[i + 1] - vTable[i]);
        st.percent = pTable[i] + (int)(ratio * (pTable[i + 1] - pTable[i]) + 0.5f);
        break;
      }
    }
  }
  return st;
}

static String formatBatteryText(const BatteryStatus& b) {
  if (!b.connected) return "未接电量检测电路（GPIO3悬空）";
  return String(b.percent) + "% (" + String(b.voltage, 2) + "V)";
}
