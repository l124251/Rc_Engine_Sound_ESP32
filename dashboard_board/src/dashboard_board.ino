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
#include "screen2.h"

// ===== 用户可调 =====
uint8_t dashRotation = 1;      // 3 = 正常, 1 = 上下颠倒 (与主板一致)
uint16_t linkTimeoutMs = 1500; // 超过此时间未收到新数据 => 判定失联
int dashBootLogo = 2;          // 开机画面: 0=无 1=JY->MAN(需私有皮肤) 2=TheDIYGuy 3=斯堪尼亚 4=奔驰(需私有皮肤) 5=Frevic
bool dashIpsPanel = true;      // 本屏为 IPS 版本: true = 关闭 REDTAB 色彩反相 (黑底); 普通 TFT 屏设 false
bool dashSwapIndicators = true; // 屏幕左右镜像: 屏装反(旋转180)时图标与实际相反, 设 true 互换左右转向图标

// ===== 双屏拓展 (screen2.h) =====
bool dashScreen2Enabled = false; // 双屏拓展暂停, 接线后改 true // 接了第二块屏才开 (GPIO5=CS2, GPIO2=DC2)
uint8_t s2Page = 0;             // 0=时钟 1=导航 2=倒车雷达 (倒车自动切2)
uint32_t s2AutoReturnMs = 10000; // 倒车页 10 秒无倒车自动回时钟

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
Screen2 screen2;
uint32_t lastReverseMillis = 0;

// ===== 屏2 页面渲染 =====
void renderClockPage()
{
    screen2.fillScreen(S2_BLACK);
    screen2.drawRectFrame(8, 8, S2_W - 16, S2_H - 16, S2_DGRAY);
    screen2.drawText(22, 16, "CLOCK", S2_CYAN);
    // 模拟时钟表盘 (millis 折算, 上电从 12:00 起走)
    uint32_t sec = millis() / 1000;
    int hh = (12 + sec / 3600) % 24;
    int mm = (sec / 60) % 60;
    int ss = sec % 60;
    int16_t cx = S2_W / 2, cy = 70, r = 28;
    screen2.drawCircle(cx, cy, r, S2_WHITE);
    for (int t = 0; t < 12; t++)
    {
        float a = t * 30.0f * DEG2RAD_F;
        screen2.drawPixel(cx + (int16_t)(sin(a) * (r - 2)), cy - (int16_t)(cos(a) * (r - 2)), S2_GRAY);
    }
    float ah = ((hh % 12) + mm / 60.0f) * 30.0f * DEG2RAD_F;
    float am = mm * 6.0f * DEG2RAD_F;
    screen2.drawLine(cx, cy, cx + (int16_t)(sin(ah) * 14), cy - (int16_t)(cos(ah) * 14), S2_WHITE);
    screen2.drawLine(cx, cy, cx + (int16_t)(sin(am) * 22), cy - (int16_t)(cos(am) * 22), S2_YELLOW);
    char buf[9];
    sprintf(buf, "%02d:%02d", hh, mm);
    screen2.drawText(22, 118, buf, S2_GREEN, 2);
    sprintf(buf, "%02d S", ss);
    screen2.drawText(26, 144, buf, S2_DGRAY);
}

void renderNavPage(uint16_t speed)
{
    screen2.fillScreen(S2_BLACK);
    screen2.drawText(14, 10, "NAV SIM", S2_CYAN);
    // 道路: 两条纵向边线 + 中线虚线, 虚线随速度滚动
    static int16_t scroll = 0;
    scroll = (scroll + (int16_t)(speed / 40 + 1)) % 24;
    screen2.drawLine(20, 24, 20, S2_H - 8, S2_GRAY);
    screen2.drawLine(60, 24, 60, S2_H - 8, S2_GRAY);
    for (int16_t y = 24 - 24 + scroll; y < S2_H - 8; y += 24)
        if (y >= 24)
            screen2.drawLine(40, y, 40, y + 12, S2_WHITE);
    // 自车图标
    screen2.fillRect(36, S2_H - 34, 8, 12, S2_GREEN);
    // 顶部距离信息
    char buf[16];
    sprintf(buf, "%d KM/H", (speed * 10) / 11);
    screen2.drawText(10, S2_H - 16, buf, S2_YELLOW);
}

void renderRadarPage(uint16_t speed)
{
    screen2.fillScreen(S2_BLACK);
    screen2.drawText(18, 8, "BACK", S2_RED);
    int16_t cx = S2_W / 2, cy = 100;
    // 同心弧 (由近及远: 红黄绿)
    screen2.drawCircle(cx, cy, 18, S2_RED);
    screen2.drawCircle(cx, cy, 30, S2_ORANGE);
    screen2.drawCircle(cx, cy, 42, S2_GREEN);
    // 扫描线摆动
    static float sweep = 0;
    sweep += 0.15f;
    float a = -90.0f + sin(sweep) * 55.0f;
    a *= DEG2RAD_F;
    screen2.drawLine(cx, cy, cx + (int16_t)(cos(a) * 46), cy + (int16_t)(sin(a) * 46), S2_CYAN);
    char buf[16];
    sprintf(buf, "-%.1f M", speed > 0 ? 0.5 : 1.2);
    screen2.drawText(22, 20, buf, S2_WHITE, 1);
}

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
  bool indL = d.flags & 0x01, indR = d.flags & 0x02;
  if (dashSwapIndicators)
  { // fork: 屏幕物理朝向导致左右镜像时互换显示
      bool t = indL; indL = indR; indR = t;
  }
  dashboard.setLeftIndicator(!linkLost && indL);
  dashboard.setRightIndicator(!linkLost && indR);
  dashboard.setLowBeamIndicator(!linkLost && (d.flags & 0x04));
  dashboard.setHighBeamIndicator(!linkLost && (d.flags & 0x08));
  dashboard.setFogLightIndicator(!linkLost && (d.flags & 0x10));
}

void setup()
{
  Serial.begin(115200);

  // 屏初始化 + 开机动画
  dashboard.init(dashRotation, dashBootLogo, dashIpsPanel);
  startAnimation();

  // 第二块屏 (车载电脑页): 与主屏共享 SCL/SDI/RES, 独立 CS=GPIO5 DC=GPIO2
  if (dashScreen2Enabled)
  {
    screen2.begin();
    Serial.println("Screen2 (nav/clock/radar) ready");
  }

  // ESP-NOW 初始化 (与拖车接收端同款流程)
  WiFi.mode(WIFI_STA);
  WiFi.disconnect();
  pinMode(0, INPUT_PULLUP); // 屏2 切页按键 (BOOT)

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

  // ===== 屏2: 车载电脑页 (时钟/导航/倒车雷达) =====
  if (dashScreen2Enabled)
  {
    // BOOT 键 (GPIO0) 短按: 时钟 <-> 导航 手动切页 (雷达页由倒车自动触发)
    static uint8_t lastBoot = HIGH;
    uint8_t boot = digitalRead(0);
    if (lastBoot == HIGH && boot == LOW && s2Page != 2)
    {
        s2Page = (s2Page == 0) ? 1 : 0;
        delay(200); // 简易消抖
    }
    lastBoot = boot;

    static uint32_t lastS2Millis = 0;
    static uint8_t lastPage = 0xFF;
    static uint16_t lastSpd = 0xFFFF;

    bool reversing = !linkLost && (d.gear == -1);
    if (reversing)
    {
        s2Page = 2; // 倒车自动切雷达页
        lastReverseMillis = millis();
    }
    else if (s2Page == 2 && millis() - lastReverseMillis > s2AutoReturnMs)
    {
        s2Page = 0; // 10 秒无倒车回时钟页
    }

    // 时钟页 1 秒一刷, 导航/雷达页 ~8fps
    uint32_t period = (s2Page == 0) ? 1000 : 120;
    bool speedChanged = (d.speed != lastSpd);
    if (millis() - lastS2Millis >= period || s2Page != lastPage ||
        (s2Page == 1 && speedChanged))
    {
        lastS2Millis = millis();
        lastPage = s2Page;
        lastSpd = d.speed;
        uint16_t spd = linkLost ? 0 : d.speed;
        switch (s2Page)
        {
            case 0: renderClockPage(); break;
            case 1: renderNavPage(spd); break;
            case 2: renderRadarPage(spd); break;
        }
    }
  }
}
