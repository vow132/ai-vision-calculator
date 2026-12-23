# AI Vision Scientific Calculator (`ai_calc_pro` v3.2)

基于 **ESP32-S3-N16R8-CAM + OV3660** 的开源全学科拍照解答固件底座（适配改装晨光 82MS 科学计算器外壳），零第三方依赖库，解压即可用 Arduino IDE 编译烧录。

> **免责声明 / Notice**：本项目为开源 DIY 嵌入式学习与桌面辅助工具，用户自备 OpenAI 兼容 API Key，零后端服务器依赖。

## 核心特性

- **双核 0 延迟秒切**：默认开机进入普通计算器伪装模式（关闭 Wi-Fi 射频与摄像头）；双击 `BOOT` 瞬间在 `CALC` / `AI` 模式间切换，后台任务自动作废，无需等待 AI 返回。
- **全学科通用 + 课堂小测双语对照**：内置 4 套提示词预设（全科极简 / 全科分步 / 纯英文简洁 / **中英小测逐句对照**），支持数学、理化、伦理、概念与选择题。
- **手机端管理后台 + Captive Portal 自动弹窗**：长按 `BOOT` 2.5 秒开启热点（默认 `Calc-Admin` / `12345678`），手机连接后自动弹出配置页（或访问 `http://192.168.4.1`）：
  - **3 组 Wi-Fi 自动切换** + **3 组 API 槽位快捷切换**
  - **一键自动获取模型列表**（填写 URL 和 Key 后自动拉取 `/v1/models`）
  - **防抖双帧快门**（延时 350ms 连拍 2 帧择优）+ **90 秒无操作自动伪装回 `0.`**
  - **实时运行日志**（免插线排错）+ **配置 JSON 导入/导出**
  - **无线 OTA 固件升级**（支持断线安全中止）
  - **软件安全**：自定义热点密码、可选管理 PIN 码、不向前端回传明文密码/Key
- **电池电量自动检测**：`GPIO3`（ADC1）11 点 1S 锂电池非线性电压查表法；未焊分压电阻时自动识别为悬空不报假电量。
- **硬件看门狗与恢复出厂**：全链路安全喂狗，支持网页一键重置或开机按住 `BOOT` 8 秒恢复出厂。

## 硬件配置（已验证）

| 模块 | 型号 / 规格 | 备注 |
| --- | --- | --- |
| 主控 + 镜头 | ESP32-S3-N16R8-CAM + OV3660 | 16MB Flash + 8MB OPI PSRAM |
| 显示屏（预留） | 2.13 寸黑白局刷墨水屏裸屏 + V1.5 驱动板 | 后续接入 `onDisplayShowCalcZero / onDisplayShowStatus` 钩子 |
| 按键扩展（预留） | MCP23017-E/SS (I2C `0x20`) | `SDA=GPIO1`, `SCL=GPIO2` |
| 电量检测（可选） | 两颗 `100kΩ` 分压电阻 | `BAT+ → 100kΩ → GPIO3 → 100kΩ → GND` |

## Arduino IDE 烧录设置

1. 打开 `ai_calc_pro/ai_calc_pro.ino`（务必保持文件夹名与 `.ino` 同名）。
2. 安装 **esp32 by Espressif Systems**（Core 3.x / 4.x）。
3. **工具（Tools）** 设置：
   - **Board**: `ESP32S3 Dev Module`
   - **USB CDC On Boot**: `Enabled`
   - **Flash Size**: `16MB (128Mb)`
   - **Partition Scheme**: `16M Flash (3MB APP/9.9MB FATFS)` *(OTA 必选)*
   - **PSRAM**: `OPI PSRAM`
   - **Upload Speed**: `115200`
4. 选择对应串口并点击上传。

## 按键操作（裸板测试阶段）

| 操作 | 功能 |
| --- | --- |
| 开机默认 | 普通计算器伪装模式（关 Wi-Fi、关镜头） |
| **双击 `BOOT`** | 0 延迟秒切 `CALC` ⇄ `AI` 模式 |
| **单击 `BOOT`** | AI 模式下触发防抖双帧拍照并上传解题 |
| **长按 `BOOT` 2.5s** | 打开 / 退出手机管理后台 (`192.168.4.1`) |
| **开机按住 `BOOT` 8s** | 清空 NVS 配置恢复出厂设置 |

## 安全与许可

- 本项目采用 [MIT License](LICENSE)。
- 安全注意事项、TLS 根证书替换说明及漏洞报告方式见 [SECURITY.md](SECURITY.md)。
- 参与代码贡献请先阅读 [CONTRIBUTING.md](CONTRIBUTING.md)。
