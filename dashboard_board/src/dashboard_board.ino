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
bool dashBootRgb = false;      // 开机画面色彩顺序: false = BGR(默认), true = RGB (红蓝互换时用)
bool dashGaugeRgb = false;     // 仪表盘色彩顺序: false = BGR(默认), true = RGB (与开机画面独立)
bool dashSwapIndicators = true; // 屏幕左右镜像: 屏装反(旋转180)时图标与实际相反, 设 true 互换左右转向图标

// ===== 双屏拓展 (screen2.h) =====
bool dashScreen2Enabled = false; // 屏2 停用 (发动机 EMI 干扰排查中): 副板只跑屏1仪表
uint8_t s2Rotation = 1;         // 屏2 方向: 1=横屏160x80(默认) 3=横屏180 0=竖屏 2=竖屏180
bool s2Rgb = true;              // 屏2 色彩顺序: true=RGB(此屏出厂) false=BGR (红蓝互换时改)
bool s2Invert = false;          // 屏2 反相: false=IPS不反相(默认), true=普通TFT反相
// 屏2 = 纯时钟: 切页/开机画面/联动功能已全部退出 (渲染函数保留备用, 不再调用)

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
  uint16_t auxCh;         // 屏2切页通道值 (1000-2000, 0=未启用) — 必须与主板一致
} dash_message;

volatile dash_message dashData;
volatile bool dataReceived = false;
volatile uint32_t lastRxMillis = 0;

Dashboard dashboard;
Screen2 screen2;
uint32_t lastReverseMillis = 0;

// ===== 屏2 独立开机画面 (仿两张中控 UI 试水) =====
// 棕色暖调菜单页 (仿 360che 重卡中控主页)
void s2BootBrownMenu()
{
    // 背景: 深棕渐变 (三段近似)
    screen2.fillRect(0, 0, 160, 28, 0x5A84);        // 顶部深棕
    screen2.fillRect(0, 28, 160, 30, 0x738E);       // 中段棕
    screen2.fillRect(0, 58, 160, 22, 0x5A84);       // 底部深棕
    // 中央金属圆环 + 五角星
    int16_t cx = 80, cy = 40;
    screen2.drawCircle(cx, cy, 22, 0xD69A);         // 银环外
    screen2.drawCircle(cx, cy, 20, 0x8C71);         // 银环内
    screen2.drawCircle(cx, cy, 17, 0x3146);         // 深色内底
    // 五角星 (5 顶点连线)
    float pt[10];
    for (int k = 0; k < 5; k++)
    {
        float a = (-90 + k * 72) * DEG2RAD_F;
        pt[k * 2] = cx + cos(a) * 14;
        pt[k * 2 + 1] = cy + sin(a) * 14;
    }
    for (int k = 0; k < 5; k++) // 隔点相连 = 五角星
    {
        int a = k * 2, b = ((k + 2) * 2) % 10;
        screen2.drawLine((int16_t)pt[a], (int16_t)pt[a + 1],
                         (int16_t)pt[b], (int16_t)pt[b + 1], 0xC618);
    }
    screen2.drawCircle(cx, cy, 4, 0xE0B8);          // 中心亮
    // 左右两列菜单项: 色块图标 + 横线文字位
    const uint16_t iconsL[4] = {0x07E0, 0xF800, 0x07FF, 0xFFE0};
    const uint16_t iconsR[4] = {0xF188, 0x051D, 0x8410, 0xFD20};
    for (int k = 0; k < 4; k++)
    {
        int16_t y = 8 + k * 18;
        screen2.fillRect(10, y, 10, 10, iconsL[k]);
        screen2.fillRect(24, y + 4, 26, 2, 0xCE79);  // 文字占位线
        screen2.fillRect(140, y, 10, 10, iconsR[k]);
        screen2.fillRect(110, y + 4, 26, 2, 0xCE79);
    }
    // 底部: 设置齿轮
    screen2.drawCircle(cx, 72, 5, 0xC618);
    for (int k = 0; k < 8; k++)
    {
        float a = k * 45 * DEG2RAD_F;
        screen2.drawPixel(cx + (int16_t)(cos(a) * 7), 72 + (int16_t)(sin(a) * 7), 0xC618);
    }
}

// 蓝色科技页 (仿 AIGC 未来卡车中控概念图)
void s2BootTechTruck()
{
    screen2.fillRect(0, 0, 160, 80, 0x0841);         // 深蓝底
    // 顶部 HUD 细线 + 刻度点
    screen2.drawLine(0, 6, 160, 6, 0x1145);
    for (int16_t x = 4; x < 160; x += 12)
        screen2.drawPixel(x, 6, 0x2A6F);
    // 中央光环 (home 键意象)
    screen2.drawCircle(80, 16, 8, 0x05BF);
    screen2.drawCircle(80, 16, 5, 0x0FEF);
    screen2.drawPixel(80, 16, S2_WHITE);
    // 卡车正面剪影 (中下部): 驾驶室+格栅+大灯+轮
    int16_t bx = 80, by = 46; // 车中心
    screen2.fillRect(bx - 26, by - 20, 52, 16, 0x10A2);      // 车顶/挡风
    screen2.fillRect(bx - 22, by - 17, 44, 9, 0x194A);       // 挡风玻璃亮
    screen2.fillRect(bx - 28, by - 4, 56, 14, 0x0B51);       // 车身/格栅
    for (int16_t g = 0; g < 4; g++)                          // 横向格栅条
        screen2.drawLine(bx - 24, by - 2 + g * 3, bx + 24, by - 2 + g * 3, 0x2967);
    screen2.fillRect(bx - 28, by - 6, 8, 3, 0x07FF);         // 左大灯
    screen2.fillRect(bx + 20, by - 6, 8, 3, 0x07FF);         // 右大灯
    screen2.fillRect(bx - 24, by + 10, 10, 6, 0x0841);       // 左轮暗
    screen2.fillRect(bx + 14, by + 10, 10, 6, 0x0841);       // 右轮暗
    screen2.drawCircle(bx - 19, by + 13, 3, 0x31EF);
    screen2.drawCircle(bx + 19, by + 13, 3, 0x31EF);
    // 两侧雷达弧 (科技纹)
    for (int k = 0; k < 3; k++)
    {
        drawArcSeg(14, 46, 10 + k * 5, 250, 290, 0x1145);
        drawArcSeg(146, 46, 10 + k * 5, 70, 110, 0x1145);
    }
    // 底部功能方块栏
    for (int k = 0; k < 6; k++)
    {
        int16_t x = 12 + k * 24;
        screen2.drawRectFrame(x, 66, 18, 10, 0x2A6F);
        screen2.fillRect(x + 3, 69, 12, 4, 0x1145);
    }
    // 顶部文字占位 (点阵短横)
    for (int16_t x = 20; x < 140; x += 10)
        screen2.drawLine(x, 2, x + 6, 2, 0x194A);
}

void s2ShowBoot(uint8_t mode)
{
    if (mode == 0)
        return;
    screen2.fillScreen(S2_BLACK);
    if (mode == 2)
        s2BootTechTruck();
    else
        s2BootBrownMenu();
    delay(2500); // 展示 2.5 秒后进入正常页面
}

// ===== 屏2 页面渲染 (横屏 160x80 布局) =====
void drawArcSeg(int16_t cx, int16_t cy, int16_t r, int16_t a0deg, int16_t a1deg, uint16_t c)
{
    if (a1deg < a0deg)
        a1deg += 360; // 支持跨 0 度长弧
    for (int16_t a = a0deg; a <= a1deg; a += 2)
    {
        float rad = a * DEG2RAD_F;
        screen2.drawPixel(cx + (int16_t)(cos(rad) * r), cy + (int16_t)(sin(rad) * r), c);
    }
}

// ===== 屏2 页 3 已删除: 仪表台镜像与屏1职责重叠, 屏2 纯中控角色 =====

// ===== 屏2 页 4: 中控 (仿斯堪尼亚 FM 收音机界面) =====
void renderRadioPage()
{
    screen2.fillScreen(S2_BLACK);

    // ---- 左侧竖排菜单栏 (x 0..13) ----
    screen2.fillRect(0, 0, 14, 80, S2_DGRAY);
    screen2.fillRect(0, 34, 14, 12, S2_BLUE); // 当前项(音乐)高亮
    screen2.drawRectFrame(4, 4, 6, 5, S2_WHITE);  // 火车头(车辆)
    screen2.drawLine(3, 17, 7, 13, S2_WHITE);     // 房子顶
    screen2.drawLine(7, 13, 11, 17, S2_WHITE);
    screen2.drawRectFrame(4, 23, 6, 5, S2_GRAY);  // 应用网格
    screen2.drawText(5, 36, "J", S2_WHITE, 2);    // 音符(近似)
    screen2.drawRectFrame(4, 52, 6, 9, S2_GRAY);  // 手机
    screen2.drawRectFrame(4, 66, 6, 6, S2_GRAY);  // 空调
    screen2.drawLine(5, 68, 9, 70, S2_GRAY);
    screen2.drawLine(9, 68, 5, 70, S2_GRAY);

    // ---- 顶栏: 标题 + 时间 ----
    screen2.drawText(20, 3, "FM", S2_WHITE, 2);
    uint32_t sec = millis() / 1000;
    char buf[12];
    sprintf(buf, "%02d:%02d", (3 + sec / 3600) % 24, (sec / 60) % 60);
    screen2.drawText(128, 4, buf, S2_GRAY);

    // ---- 中部: 频率卡片 (橙色系, 仿原图渐变) ----
    screen2.fillRect(34, 16, 34, 20, S2_ORANGE);   // 卡片1 88.8 (当前台)
    screen2.drawText(38, 19, "88.8", S2_BLACK);
    screen2.drawText(38, 28, "MHz", S2_BLACK);
    screen2.drawLine(50, 38, 54, 42, S2_WHITE);    // 当前台角标 V
    screen2.drawLine(54, 38, 58, 42, S2_WHITE);
    screen2.fillRect(74, 16, 34, 20, 0xFA20);      // 卡片2 95.3
    screen2.drawText(78, 19, "95.3", S2_BLACK);
    screen2.drawText(78, 28, "MHz", S2_BLACK);
    screen2.fillRect(114, 16, 30, 20, 0xC010);     // 卡片3 (暗示可滚动)
    screen2.drawText(118, 19, "101", S2_BLACK);
    screen2.drawText(118, 28, "MHz", S2_BLACK);

    // ---- 当前频率大字 ----
    screen2.drawText(34, 46, "88.8 MHz", S2_WHITE, 2);

    // ---- 右侧播放控制: 播放 / 收藏星 / 全屏框 ----
    int16_t py = 48;
    screen2.drawLine(116, py, 116, py + 10, S2_WHITE);
    screen2.drawLine(116, py, 126, py + 5, S2_WHITE);
    screen2.drawLine(126, py + 5, 116, py + 10, S2_WHITE);
    screen2.drawText(134, py + 1, "*", S2_YELLOW);
    screen2.drawRectFrame(146, py + 1, 8, 8, S2_GRAY);

    // ---- 底栏: 空调带 ----
    screen2.fillRect(0, 66, 160, 14, S2_DGRAY);
    screen2.drawText(20, 70, "-", S2_WHITE);
    screen2.drawText(32, 70, "18.0C", S2_CYAN);
    screen2.drawText(64, 70, "+", S2_WHITE);
    screen2.drawText(84, 70, "AUTO", S2_WHITE);
    screen2.drawText(112, 70, "-", S2_WHITE);
    screen2.drawText(122, 70, "0", S2_CYAN);
    screen2.drawText(132, 70, "+", S2_WHITE);
}

void renderClockPage()
{
    screen2.fillScreen(S2_BLACK);
    uint32_t sec = millis() / 1000;
    int hh = (12 + sec / 3600) % 24;
    int mm = (sec / 60) % 60;
    int ss = sec % 60;
    int16_t cx = 50, cy = 40, r = 30;
    screen2.drawCircle(cx, cy, r, S2_GRAY);
    for (int t = 0; t < 12; t++)
    {
        float a = t * 30.0f * DEG2RAD_F;
        screen2.drawPixel(cx + (int16_t)(cos(a) * (r - 3)), cy + (int16_t)(sin(a) * (r - 3)), S2_WHITE);
    }
    float ah = ((hh % 12) + mm / 60.0f) * 30.0f * DEG2RAD_F;
    float am = mm * 6.0f * DEG2RAD_F;
    float as = ss * 6.0f * DEG2RAD_F;
    screen2.drawLine(cx, cy, cx + (int16_t)(cos(ah) * 14), cy + (int16_t)(sin(ah) * 14), S2_WHITE);
    screen2.drawLine(cx, cy, cx + (int16_t)(cos(am) * 22), cy + (int16_t)(sin(am) * 22), S2_YELLOW);
    screen2.drawLine(cx, cy, cx + (int16_t)(cos(as) * 26), cy + (int16_t)(sin(as) * 26), S2_RED);
    char buf[12];
    sprintf(buf, "%02d:%02d", hh, mm);
    screen2.drawText(100, 28, buf, S2_WHITE, 2);
    sprintf(buf, "%02d SEC", ss);
    screen2.drawText(100, 50, buf, S2_GRAY);
    screen2.drawText(100, 10, "CLOCK", S2_CYAN);
}

// 导航页: 横向滚动的双车道道路 (匀速动画, 与车速无关)
void renderNavPage()
{
    screen2.fillScreen(S2_BLACK);
    screen2.drawText(60, 4, "NAV SIM", S2_CYAN);
    static int16_t scroll = 0;
    scroll = (scroll + 2) % 24;
    screen2.drawLine(0, 24, 160, 24, S2_GRAY);
    screen2.drawLine(0, 64, 160, 64, S2_GRAY);
    for (int16_t x = -24 + scroll; x < 160; x += 24)
    {
        if (x >= 0)
            screen2.drawLine(x, 44, x + 12, 44, S2_WHITE);
    }
    screen2.drawText(52, 30, "AUTO", S2_YELLOW, 2);
}

// 倒车雷达页: 上半圆扫描 (演示动画; 屏2 无传感数据, 距离为固定值)
void renderRadarPage()
{
    screen2.fillScreen(S2_BLACK);
    screen2.drawText(52, 4, "REVERSE", S2_ORANGE);
    int16_t cx = 80, cy = 74;
    for (int16_t rr = 12; rr <= 48; rr += 12)
        drawArcSeg(cx, cy, rr, 180, 360, S2_DGRAY);
    static float sweep = 0;
    sweep += 0.15f;
    float a = -90.0f + sin(sweep) * 55.0f;
    a *= DEG2RAD_F;
    screen2.drawLine(cx, cy, cx + (int16_t)(cos(a) * 48), cy + (int16_t)(sin(a) * 48), S2_ORANGE);
    screen2.drawText(56, 20, "-1.2 M", S2_WHITE, 2);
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

  // 屏初始化 -> 开机画面(独立色彩) -> 仪表盘(独立色彩) -> 扫针动画
  dashboard.init(dashRotation, dashIpsPanel);
  dashboard.showBootScreen(dashBootLogo, dashBootRgb);
  dashboard.startDashboard(dashGaugeRgb);
  startAnimation();

  // 第二块屏 (车载电脑页): 与主屏共享 SCL/SDI/RES, 独立 CS=GPIO5 DC=GPIO2
  if (dashScreen2Enabled)
  {
    screen2.begin(s2Rotation, s2Rgb, s2Invert);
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

// ===== 屏2 渲染调度 (最终形态: 纯时钟页, 无任何联动功能) =====
void renderScreen2Loop(const dash_message &d, bool linkLost)
{
  (void)d;
  (void)linkLost;
  if (!dashScreen2Enabled)
    return;
  static uint32_t lastTick = 0;
  if (millis() - lastTick < 1000)
    return; // 1 秒一跳
  lastTick = millis();
  renderClockPage();
}

void loop()
{
  static uint32_t lastDrawMillis = 0;

  // ~25fps 上限, 与主板帧率一致
  if (millis() - lastDrawMillis < 40)
    return;
  lastDrawMillis = millis();

  if (!dataReceived)
  {
    // 从未收到数据: 屏1保持开机动画画面; 屏2仍渲染失联态表盘 (方便单板调试)
    dash_message d0;
    memset(&d0, 0, sizeof(d0));
    renderScreen2Loop(d0, true);
    return;
  }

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

  // ===== 屏2: 车载电脑页 (表盘/时钟/导航/倒车雷达) =====
  renderScreen2Loop(d, linkLost);
}
