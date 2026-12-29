/*
   ESP32 无线仪表盘副板固件 (fork 新增, 第三块板专用)

   角色: 只负责两件事 —— 接收主车板经 ESP-NOW 发来的仪表盘数据 (dashData),
         并驱动 0.96" ST7735 SPI 屏渲染. 不接遥控器、不控灯光、不出声音.

   与主板的协议: 结构体必须与 src/src.ino 中 dash_message 定义逐字段一致.

   接线 (屏 -> 副板):
     SCL -> GPIO18   SDI -> GPIO23   RES -> GPIO21   DC  -> GPIO19
     CS  -> GND      BACK-> 3V3      VCC -> 5V       GND -> GND
   (与主板 PCB 上 "SPI LCD dashboard" 排针定义相同, 副板用裸模块时按此接)

   首次烧录后打开串口 (115200): 会打印本板 MAC 地址,
   把它填到主板 9_Dashboard.h 的 defaultDashBroadcastAddress[] 里.
*/

#include <Arduino.h>
#include <WiFi.h>
#include <esp_now.h>
#include "dashboard.h"

// ===== 用户可调 =====
uint8_t dashRotation = 1;      // 3 = 正常, 1 = 上下颠倒 (与主板一致)
uint16_t linkTimeoutMs = 1500; // 超过此时间未收到新数据 => 判定失联
bool dashShowLogo = true;      // 开机画面: true = TheDIYGuy999 logo, false = 直接扫针动画
bool dashIpsPanel = true;      // 本屏为 IPS 版本: true = 关闭 REDTAB 色彩反相 (黑底); 普通 TFT 屏设 false

// ===== 数据包 (必须与主板 dash_message 完全一致) =====
typedef struct dash_message
{
  uint32_t seq;
  uint16_t rpm;
  uint16_t speed;
  uint16_t fuel;
  uint16_t adblue;
  uint16_t voltage;       // 0.01V
  uint16_t voltThreshold; // 0.01V
  int8_t gear;            // -1 倒档, 0 空挡, 1.. 前进档
  uint8_t flags;          // bit0 左转向 bit1 右转向 bit2 近光 bit3 远光 bit4 雾灯 bit5 引擎运转
} dash_message;

volatile dash_message dashData;
volatile bool dataReceived = false;
volatile uint32_t lastRxMillis = 0;

Dashboard dashboard;

// ===== ESP-NOW 接收回调 =====
void IRAM_ATTR OnDataRecv(const uint8_t *mac, const uint8_t *incomingData, int len)
{
  if (len == sizeof(dash_message))
  {
    memcpy((void *)&dashData, incomingData, sizeof(dash_message));
    dataReceived = true;
    lastRxMillis = millis();
  }
}

// ===== 开机扫针动画 (未收到数据前本地播放, 与主板 engineStartAnimation 视觉一致) =====
void startAnimation()
{
  bool dirUp = true;
  for (int step = 0; step <= 100; step++)
  {
    int16_t p = dirUp ? step : (100 - step);
    if (step == 50)
      dirUp = false;
    // 前半程升, 后半程降; 用 0..50 归一
    int16_t q = (p > 50) ? (100 - p) : p; // 0..50
    dashboard.setSpeed(q * (SPEED_MAX - SPEED_MIN) / 50 + SPEED_MIN);
    dashboard.setRPM(q * (RPM_MAX - RPM_MIN) / 50 + RPM_MIN);
    dashboard.setFuelLevel(q * (FUEL_MAX - FUEL_MIN) / 50 + FUEL_MIN);
    dashboard.setAdBlueLevel(q * (ADBLUE_MAX - ADBLUE_MIN) / 50 + ADBLUE_MIN);
    delay(28);
    if (dataReceived)
      return; // 数据已到, 提前结束动画
  }
}

// ===== 渲染缓存 (只在数值变化时重画, 与主板省 CPU 思路一致) =====
struct RenderCache
{
  int32_t rpm = -1, speed = -1, fuel = -1, adblue = -1;
  int32_t voltage = -1;
  int32_t gear = -99;
  int32_t flags = -1;
} cache;

void renderFrame(dash_message &d, bool linkLost)
{
  dashboard.setSpeed(d.speed);
  dashboard.setRPM(d.rpm);
  dashboard.setFuelLevel(d.fuel);
  dashboard.setAdBlueLevel(d.adblue);

  if (d.voltage > 0)
    dashboard.setVolt((float)d.voltage / 100.0f, (float)d.voltThreshold / 100.0f);

  dashboard.setGear(linkLost ? -99 : d.gear); // 失联时不显示档位
  dashboard.setLeftIndicator(!linkLost && (d.flags & 0x01));
  dashboard.setRightIndicator(!linkLost && (d.flags & 0x02));
  dashboard.setLowBeamIndicator(!linkLost && (d.flags & 0x04));
  dashboard.setHighBeamIndicator(!linkLost && (d.flags & 0x08));
  dashboard.setFogLightIndicator(!linkLost && (d.flags & 0x10));
}

void setup()
{
  Serial.begin(115200);

  // 屏初始化 + 开机动画
  dashboard.init(dashRotation, dashShowLogo, dashIpsPanel);
  startAnimation();

  // ESP-NOW 初始化 (与拖车接收端同款流程)
  WiFi.mode(WIFI_STA);
  WiFi.disconnect();

  Serial.println();
  Serial.println("Dashboard board MAC address (fill it into 9_Dashboard.h of the main board):");
  Serial.println(WiFi.macAddress());

  if (esp_now_init() != ESP_OK)
  {
    Serial.println("Error initializing ESP-NOW!");
    return;
  }
  esp_now_register_recv_cb(OnDataRecv);

  Serial.println("Wireless dashboard ready, waiting for data...");
}

void loop()
{
  static uint32_t lastDrawMillis = 0;

  // ~25fps 上限, 与主板帧率一致
  if (millis() - lastDrawMillis < 40)
    return;
  lastDrawMillis = millis();

  if (!dataReceived)
    return; // 从未收到数据: 保持开机动画后的画面

  // 取快照 (回调随时可能更新, 拷贝后渲染)
  dash_message d;
  noInterrupts();
  d = (const dash_message &)dashData;
  interrupts();

  bool linkLost = (millis() - lastRxMillis > linkTimeoutMs);

  // 变化检测: 指针类数值或标志位有变化才重画 (失联状态变化也触发)
  static bool lastLinkLost = false;
  if (d.rpm != cache.rpm || d.speed != cache.speed ||
      d.fuel != cache.fuel || d.adblue != cache.adblue ||
      d.voltage != cache.voltage || d.gear != cache.gear ||
      d.flags != cache.flags || linkLost != lastLinkLost)
  {
    renderFrame(d, linkLost);
    cache.rpm = d.rpm;
    cache.speed = d.speed;
    cache.fuel = d.fuel;
    cache.adblue = d.adblue;
    cache.voltage = d.voltage;
    cache.gear = d.gear;
    cache.flags = d.flags;

    if (linkLost != lastLinkLost)
    {
      lastLinkLost = linkLost;
      Serial.println(linkLost ? "Link lost! (no data > timeout)" : "Link restored.");
    }
  }
}
