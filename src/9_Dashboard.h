#include <Arduino.h>

/* DASHBOARD SETTINGS ************************************************************************************************
 *
 * for the Dashboard by Gamadril :https://github.com/Gamadril/Rc_Engine_Sound_ESP32
 *
 * Before you can use it (not required, if Visual Studio Code is used instead of Arduino, see platformio.ini in this case):
 * create the folder TFT_eSPI_Setups inside your Arduino TFT_eSPI library directory
 * move/copy the file Setup43_ST7735_ESP32_80x160.h to TFT_eSPI_Setups directory
 * replace the line #include <User_Setup.h> in the file User_Setup_Select.h inside TFT_eSPI library folder with #include <TFT_eSPI_Setups/Setup43_ST7735_ESP32_80x160.h>
 * modify the Setup43_ST7735_ESP32_80x160.h file if you use other pins for the display connection
 */

// #define SPI_DASHBOARD // A 0.96" SPI LCD is used as dashboard: https://www.ebay.ch/itm/174458054566?hash=item289e82a7a6:g:LpAAAOSwtL1fdDtI
 //#define FREVIC_DASHBOARD // Alternative Dashboard from Vrevic (for now you need to define it in src/dashboard.h): https://www.rc-modellbau-portal.de/index.php?threads/esp32-arduino-rc-sound-und-licht-controller.7183/post-490891
/* WARNING:
 * Pins 18 (SCL), 19 (DC), 21 (RES) & 23 (SDA) are used for the dashboard in this case!
 * The dispay CS pin needs to be connected to GND.
 * Shaker, sidelights and both beacon flashers will not work!
 */

uint8_t dashRotation = 1; // 3 = normal, 1 = upside down

// ===== 无线仪表盘 (fork 新功能) =====
// 仪表盘渲染交给第二块 ESP32 (经 ESP-NOW), 主板 18/19/21/23 引脚保持空闲,
// Shaker / 侧灯 / 蓝闪灯可与仪表盘同时使用.
// 与 SPI_DASHBOARD 互斥; 需要 0_generalSettings.h 中的 ENABLE_WIRELESS.
// 副板 MAC 在副板开机串口打印, 填入下方数组 (规则同 10_Trailer.h).
#define WIRELESS_DASHBOARD
uint8_t defaultDashBroadcastAddress[] = {0xB4, 0xBF, 0xE9, 0x6B, 0x26, 0xE0}; // 仪表盘副板 MAC 地址 (实测: B4:BF:E9:6B:26:E0)
uint16_t dashKeepaliveMillis = 1000; // 无变化时的兜底发送周期 (副板据此判断失联)

// 副板屏2切页: 指定一个遥控器闲置通道 (如 8 = CH8 三档开关; 0/NONE = 不用).
// 副板按该通道档位区间直接选页: 左档=仪表台 中档=时钟 右档=中控 (页面可在副板 .ino 改).
uint8_t dashPageChannel = 8;


#define MAX_REAL_SPEED 110
int manualGearRatios[3] = {305, 165, 100}; // TAMIYA gear ratios: 1st 1:32.49, 2nd 1:17.66, 3rd 1:10.66, value div 100 (used for real shifting transmissions only!)
#define RPM_MAX 500
