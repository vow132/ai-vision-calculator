#pragma once
#include <Arduino.h>
#include "config.h"

static BatteryStatus readBatteryStatus() {
  BatteryStatus st = { false, 0.0f, -1 };
  uint32_t mvSum = 0;
  for (int i = 0; i < 8; i++) {
    mvSum += analogReadMilliVolts(BAT_ADC_PIN);
    delayMicroseconds(200);
  }
  float vBat = (mvSum / 8.0f / 1000.0f) * cfg.batDivider;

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
