#pragma once
#include <Arduino.h>
#include <esp_task_wdt.h>

// ==================== 硬件引脚定义（ESP32-S3-N16R8-CAM） ====================
// 开源复刻提示：如使用其他 ESP32-S3 摄像头板，只需修改本文件顶部引脚宏即可
#define PWDN_GPIO_NUM   -1
#define RESET_GPIO_NUM  -1
#define XCLK_GPIO_NUM   15
#define SIOD_GPIO_NUM   4
#define SIOC_GPIO_NUM   5
#define Y9_GPIO_NUM     16
#define Y8_GPIO_NUM     17
#define Y7_GPIO_NUM     18
#define Y6_GPIO_NUM     12
#define Y5_GPIO_NUM     10
#define Y4_GPIO_NUM     8
#define Y3_GPIO_NUM     9
#define Y2_GPIO_NUM     11
#define VSYNC_GPIO_NUM  6
#define HREF_GPIO_NUM   7
#define PCLK_GPIO_NUM   13

// 按键与电量检测引脚
#define BOOT_BTN_PIN    0   // 裸板测试按键：单击拍照 | 双击0延迟秒切 | 长按2.5s进后台 | 开机按住8s恢复出厂
#define BAT_ADC_PIN     3   // ADC1_CH2：BAT+ -> 100kΩ -> GPIO3 -> 100kΩ -> GND（未焊电阻自动识别为悬空）

// 固件版本号
#define FW_VERSION      "v3.3.0"

// 摄像头参数（初始化按最高 QXGA 分配 PSRAM 缓冲，运行时由后台自由切换 XGA/SXGA/UXGA/QXGA）
#define CAM_XCLK_HZ     10000000
#define CAM_MAX_FRAME   FRAMESIZE_QXGA  // 2048x1536（OV3660 物理最高，仅用于 PSRAM 缓冲上限分配）
#define CAM_JPEG_QUAL   8               // 数值越小越清晰(8对小字试卷锐度明显优于12)

// 容量常量
static const int MAX_WIFI_SLOTS  = 3;
static const int MAX_API_SLOTS   = 3;
static const int MAX_HISTORY     = 5;
static const int MAX_LOG_LINES   = 20;
static const int MAX_MODEL_ITEMS = 120;

// ==================== 4 套全学科通用提示词预设（含小测级中英逐句对照） ====================
static const char* PRESET_PROMPTS[4] = {
  // 0: 全科极简版（默认，100字内适配小屏少翻页）
  "请识别图片中的题目（支持数学、理化、伦理、概念、选择或简答题）。禁止使用Markdown和LaTeX符号，只用纯文本和普通符号(+ - × ÷ ^ √ =)。先直接给出最终答案或选项，再用1~2行写出核心公式或关键依据，总字数严格控制在100字以内。",
  // 1: 全科分步解析版
  "请识别图片中的题目（不限学科，含计算、伦理、概念、选择与问答）。禁止使用Markdown和LaTeX符号，只用纯文本符号。先给出最终答案或结论，再分2~3点简明写出核心推导步骤或论点依据，不要废话，控制在180字以内。",
  // 2: 纯英文简洁版
  "Identify and answer the question in the image (any subject: math, science, ethics, theory, or multiple-choice). No Markdown or LaTeX; plain text only. Give the final answer first, followed by 2-3 crisp quiz-style key points in under 80 English words.",
  // 3: 中英逐句对照版（课堂小测得分点风格：2~4组「一句英文+一句中文」，不长篇大论）
  "请识别图片中的题目（数学、理化、伦理、概念或选择题通用），按「课堂小测简答得分点」风格作答，禁止长篇大论、禁止Markdown和LaTeX，只用纯文本。严格采用「一句简明英文 + 换行一句对应中文翻译」输出，共写2~4组：第1组直接给出明确答案或核心结论，后1~3组只写最关键的得分依据或核心步骤，每句英文控制在15词以内，总字数控制在180字以内。"
};

// ==================== 系统状态与数据结构 ====================
enum SystemMode {
  MODE_CALC,          // 普通计算器模式（默认开机：关Wi-Fi、关镜头、0延迟伪装）
  MODE_AI_WORK,       // AI 全科拍照解题模式
  MODE_ADMIN_PORTAL   // 手机管理后台模式（192.168.4.1 + Captive Portal 自动弹窗 + OTA）
};

struct ApiProfile {
  String name;
  String url;
  String key;
  String model;
};

struct AppConfig {
  String     wifiSsid[MAX_WIFI_SLOTS];
  String     wifiPass[MAX_WIFI_SLOTS];
  String     apSsid;
  String     apPass;
  String     adminPin;          // 网页管理密码（留空表示不锁定；设置后访问敏感接口需验证）
  ApiProfile apis[MAX_API_SLOTS];
  int        activeApi;         // 当前激活的 API 槽位 0~2
  int        maxTokens;
  bool       unlimitedTokens;   // true = 请求不传 max_tokens，由模型/接口自行决定上限
  int        timeoutSec;
  int        sleepSec;          // 无操作自动伪装回 0. 休眠秒数（默认90，0=关闭）
  int        deepSleepMin;      // 计算器空闲深度休眠分钟数（默认0=关闭，1~60=按BOOT唤醒）
  bool       antiShake;         // 防抖三帧择优拍照开关
  bool       hideThink;         // 仅显示最终答案（隐藏<think>与思考链）
  bool       noCloudThink;      // 请求参数附加 enable_thinking:false（部分模型支持）
  bool       imgHighDetail;     // image_url 附加 "detail":"high"（小字试卷识别推荐）
  int        presetIdx;         // 0~3
  String     systemPrompt;
  int        camRes;            // 0=XGA(1024x768) 1=SXGA(1280x1024) 2=UXGA(1600x1200) 3=QXGA(2048x1536)
  int        camColorMode;      // 0=标准彩色 1=低饱和试卷(推荐) 2=纯黑白试卷
  bool       camFastShutter;    // 暗光优先快门防糊（GAINCEILING_8X + 硬件降噪）
  bool       hmirror;
  bool       vflip;
  int        contrast;
  int        sharpness;
  int        dispOffsetX;
  int        dispOffsetY;
  float      batDivider;        // 两颗 100kΩ 默认 2.00
};

struct BatteryStatus {
  bool  connected;
  float voltage;
  int   percent;
};

struct HistoryItem {
  String timeTag;
  String answer;
};

struct AiJobSnapshot {
  ApiProfile api;
  int        maxTokens;
  bool       unlimitedTokens;
  int        timeoutSec;
  bool       antiShake;
  bool       hideThink;
  bool       noCloudThink;
  bool       imgHighDetail;
  String     systemPrompt;
};

struct CamParamsSnapshot {
  int  camRes;
  int  camColorMode;
  bool camFastShutter;
  bool hmirror;
  bool vflip;
  int  contrast;
  int  sharpness;
};

// ==================== 全局运行态 ====================
volatile SystemMode    currentMode          = MODE_CALC;
volatile bool          abortAiFlag          = false;
volatile bool          aiBusy               = false;
volatile bool          wifiConnecting       = false;
volatile bool          needWifiReconnect    = false;
volatile bool          pendingAdminFallback = false;
volatile bool          pendingWifiOff       = false;
volatile uint32_t      currentJobId         = 0;

TaskHandle_t           aiTaskHandle         = nullptr;
TaskHandle_t           wifiTaskHandle       = nullptr;
SemaphoreHandle_t      histMutex            = nullptr;
SemaphoreHandle_t      logMutex             = nullptr;
SemaphoreHandle_t      camMutex             = nullptr;
SemaphoreHandle_t      cfgMutex             = nullptr;

AppConfig              cfg;
volatile bool          cameraReady          = false;
volatile unsigned long lastActivityMs       = 0;

static inline void touchActivity() {
  lastActivityMs = millis();
}

// ==================== 安全喂狗（仅在当前任务已注册 WDT 时喂狗，避免 Core0 报错） ====================
inline void feedWdtSafe() {
#if ESP_IDF_VERSION_MAJOR >= 5
  if (esp_task_wdt_status(nullptr) == ESP_OK) esp_task_wdt_reset();
#else
  esp_task_wdt_reset();
#endif
}

// ==================== 未来硬件扩展预留钩子 ====================
void onDisplayShowCalcZero(const char* reason);
void onDisplayShowStatus(const char* msg);
void onDisplayShowAnswer(const String& answer);
