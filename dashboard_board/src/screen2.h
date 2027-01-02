/*
   screen2.h - fork 拓展: 副板第二块 80x160 ST7735 屏 (车载电脑页)
   驱动方式: 与屏1 完全同源 —— 硬件 SPI 引擎 (VSPI, 经 GPIO 矩阵路由),
             初始化序列取自 TFT_eSPI 实测可用的 ST7735 序列, 不再手写软时序。
   接线 (MiniKIT 丝印):
     屏2 SCL -> I/O4   (VSPI-SCK 矩阵路由)
     屏2 SDI -> I/O27  (VSPI-MOSI 矩阵路由)
     屏2 DC  -> I/O16  (独立)
     屏2 CS  -> I/O5   (独立)
     屏2 RES -> I/O21  (与屏1并联)
     屏2 VCC -> 5V     BLK -> 3V3   GND -> GND
   页面: 0=时钟 1=导航 2=倒车雷达(自动) 3=与屏1同款表盘镜像
*/
#ifndef SCREEN2_H
#define SCREEN2_H

#include <Arduino.h>
#include <SPI.h>

#define S2_SCK 4
#define S2_MOSI 27
#define S2_DC 16
#define S2_CS 5

// 本模块 = TFT_eSPI 的 INITR_GREENTAB160x80 型 (偏移 26/1 实测吻合)
// 横屏 rot1: 160x80, MADCTL=MV|MY|RGB(0xA8), colstart=1, rowstart=26
// 竖屏 rot0: 80x160, MADCTL=MX|MY|RGB(0xC8), colstart=26, rowstart=1

#ifndef DEG2RAD_F
#define DEG2RAD_F 0.0174532925f
#endif

// 常用色 (RGB565)
#define S2_BLACK 0x0000
#define S2_WHITE 0xFFFF
#define S2_RED 0xF800
#define S2_GREEN 0x07E0
#define S2_BLUE 0x001F
#define S2_CYAN 0x05FF
#define S2_YELLOW 0xFFE0
#define S2_GRAY 0x4208
#define S2_DGRAY 0x2104
#define S2_ORANGE 0xFD20

static SPIClass *s2spi = nullptr;

class Screen2
{
  public:
    int16_t w = 160, h = 80;   // 当前逻辑宽/高 (begin 按旋转设定)
    uint8_t madBase = 0xA0;    // 当前旋转的 MADCTL 基值 (不含色彩位)
    bool s2SelfTest = false;   // 开机四色自检开关 (默认关: 上电直接进时钟)

    void begin(uint8_t rot = 1, bool rgb = true, bool invert = false)
    {
        pinMode(S2_CS, OUTPUT);
        pinMode(S2_DC, OUTPUT);
        digitalWrite(S2_CS, HIGH);
        digitalWrite(S2_DC, HIGH);
        if (!s2spi)
            s2spi = new SPIClass(VSPI);       // 与屏1 的 HSPI 完全独立
        s2spi->begin(S2_SCK, -1, S2_MOSI, -1); // GPIO 矩阵路由到 4/27
        s2spi->beginTransaction(SPISettings(8000000, MSBFIRST, SPI_MODE0)); // 8MHz 稳
        // RES 与屏1 并联 (GPIO21), 屏1 init 已复位过本屏
        delay(50);
        cmd(0x11);                              // sleep out
        delay(150);
        { uint8_t p3[] = {0x05, 0x3C, 0x3C}; cmd(0xB1, p3, 3); cmd(0xB2, p3, 3); }
        { uint8_t p6[] = {0x05, 0x3C, 0x3C, 0x05, 0x3C, 0x3C}; cmd(0xB3, p6, 6); }
        { uint8_t p1[] = {0x03}; cmd(0xB4, p1, 1); }
        { uint8_t p3[] = {0x28, 0x08, 0x04}; cmd(0xC0, p3, 3); }
        { uint8_t p1[] = {0xC0}; cmd(0xC1, p1, 1); }
        { uint8_t p2[] = {0x0D, 0x00}; cmd(0xC2, p2, 2); }
        { uint8_t p1[] = {0x8A}; cmd(0xC3, p1, 1); }
        { uint8_t p1[] = {0x8C}; cmd(0xC4, p1, 1); }
        { uint8_t p1[] = {0x1A}; cmd(0xC5, p1, 1); }
        // 按旋转设定 MADCTL 基值 / 偏移 / 逻辑宽高 (GREENTAB160x80 映射表)
        switch (rot & 3)
        {
            case 1:  madBase = 0xA0; ox = 1;  oy = 26; w = 160; h = 80;  break; // 横屏(默认)
            case 2:  madBase = 0x00; ox = 26; oy = 1;  w = 80;  h = 160; break; // 竖屏180
            case 3:  madBase = 0x60; ox = 1;  oy = 26; w = 160; h = 80;  break; // 横屏180
            default: madBase = 0xC0; ox = 26; oy = 1;  w = 80;  h = 160; break; // 竖屏
        }
        setColorOrder(rgb);   // madBase | 色彩位 (此屏出厂 RGB)
        { uint8_t p1[] = {0x05}; cmd(0x3A, p1, 1); }   // 16bit
        { uint8_t pg[16] = {0x04,0x22,0x07,0x0A,0x2E,0x30,0x25,0x2A,0x28,0x26,0x2E,0x3A,0x00,0x01,0x03,0x13};
          cmd(0xE0, pg, 16); }
        { uint8_t ng[16] = {0x04,0x16,0x06,0x0D,0x2D,0x26,0x23,0x27,0x27,0x25,0x2D,0x3B,0x00,0x01,0x04,0x13};
          cmd(0xE1, ng, 16); }
        setInvert(invert);                      // 默认不反相 (IPS); 普通 TFT 屏设 true
        cmd(0x29);                              // display on
        delay(50);
        // 自检序列默认关闭 (s2SelfTest=1 可临时打开验证硬件: 红/绿/蓝各0.4秒)
        if (s2SelfTest)
        {
            fillScreen(S2_RED);   delay(400);
            fillScreen(S2_GREEN); delay(400);
            fillScreen(S2_BLUE);  delay(400);
        }
        fillScreen(S2_BLACK);
        Serial.printf("S2 init done (VSPI hw @4/27, rot=%d %dx%d)\n", rot & 3, w, h);
    }

    // 运行时色彩顺序: rgb=true -> RGB (bit3=0); false -> BGR (bit3=1)
    void setColorOrder(bool rgb)
    {
        uint8_t mad = rgb ? (madBase & ~0x08) : (madBase | 0x08);
        cmd(0x36, &mad, 1);
    }

    // 运行时反相开关: true=INVON(普通TFT) false=INVOFF(IPS)
    void setInvert(bool on)
    {
        cmd(on ? 0x20 : 0x21);
    }

    void fillScreen(uint16_t c)
    {
        fillRect(0, 0, w, h, c);
    }

    void drawPixel(int16_t x, int16_t y, uint16_t c)
    {
        if (x < 0 || y < 0 || x >= w || y >= h)
            return;
        txBegin();
        dcLow(); xfer(0x2A); dcHigh();
        x16(x + ox); x16(x + ox);
        dcLow(); xfer(0x2B); dcHigh();
        x16(y + oy); x16(y + oy);
        dcLow(); xfer(0x2C); dcHigh();
        x16(c);
        txEnd();
    }

    void fillRect(int16_t x, int16_t y, int16_t rw, int16_t rh, uint16_t c)
    {
        if (x < 0) { rw += x; x = 0; }
        if (y < 0) { rh += y; y = 0; }
        if (x + rw > this->w) rw = this->w - x;
        if (y + rh > this->h) rh = this->h - y;
        if (rw <= 0 || rh <= 0)
            return;
        txBegin();
        win(x, y, x + w - 1, y + h - 1);
        dcLow(); xfer(0x2C); dcHigh();
        uint32_t n = (uint32_t)rw * rh;
        uint8_t hi = c >> 8, lo = c & 0xFF;
        while (n--)
        {
            xfer(hi);
            xfer(lo);
        }
        txEnd();
    }

    void drawLine(int16_t x0, int16_t y0, int16_t x1, int16_t y1, uint16_t c)
    {
        int16_t dx = abs(x1 - x0), sx = x0 < x1 ? 1 : -1;
        int16_t dy = -abs(y1 - y0), sy = y0 < y1 ? 1 : -1;
        int16_t err = dx + dy, e2;
        for (;;)
        {
            drawPixel(x0, y0, c);
            if (x0 == x1 && y0 == y1)
                break;
            e2 = 2 * err;
            if (e2 >= dy) { err += dy; x0 += sx; }
            if (e2 <= dx) { err += dx; y0 += sy; }
        }
    }

    void drawRectFrame(int16_t x, int16_t y, int16_t w, int16_t h, uint16_t c)
    {
        drawLine(x, y, x + w - 1, y, c);
        drawLine(x, y + h - 1, x + w - 1, y + h - 1, c);
        drawLine(x, y, x, y + h - 1, c);
        drawLine(x + w - 1, y, x + w - 1, y + h - 1, c);
    }

    void drawCircle(int16_t cx, int16_t cy, int16_t r, uint16_t c)
    {
        int16_t x = r, y = 0, err = 0;
        while (x >= y)
        {
            drawPixel(cx + x, cy + y, c); drawPixel(cx + y, cy + x, c);
            drawPixel(cx - y, cy + x, c); drawPixel(cx - x, cy + y, c);
            drawPixel(cx - x, cy - y, c); drawPixel(cx - y, cy - x, c);
            drawPixel(cx + y, cy - x, c); drawPixel(cx + x, cy - y, c);
            y++;
            err += 1 + 2 * y;
            if (2 * (err - x) + 1 > 0) { x--; err += 1 - 2 * x; }
        }
    }

    // 5x7 点阵 (数字/大写/常用符号)
    void drawText(int16_t x, int16_t y, const char *str, uint16_t c, int16_t scale = 1)
    {
        while (*str)
        {
            char ch = *str++;
            if (ch == ' ') { x += 6 * scale; continue; }
            const uint8_t *g = glyph5x7(ch);
            for (int col = 0; col < 5; col++)
            {
                uint8_t bits = g ? g[col] : 0;
                for (int row = 0; row < 7; row++)
                    if (bits & (1 << row))
                    {
                        if (scale == 1) drawPixel(x + col, y + row, c);
                        else fillRect(x + col * scale, y + row * scale, scale, scale, c);
                    }
            }
            x += 6 * scale;
        }
    }

  private:
    int16_t ox = 1, oy = 26;   // GRAM 窗口偏移 (begin 按旋转设定)

    // ---- 硬件 SPI 事务 (CS 全程保持, 兼容克隆驱动) ----
    void txBegin() { digitalWrite(S2_CS, LOW); }
    void txEnd()   { digitalWrite(S2_CS, HIGH); }
    void dcLow()   { digitalWrite(S2_DC, LOW); }
    void dcHigh()  { digitalWrite(S2_DC, HIGH); }
    void xfer(uint8_t v) { s2spi->transfer(v); }
    void x16(uint16_t v) { xfer(v >> 8); xfer(v & 0xFF); }

    void cmd(uint8_t c, const uint8_t *params = nullptr, uint8_t n = 0)
    {
        txBegin();
        dcLow(); xfer(c);
        if (n)
        {
            dcHigh();
            for (uint8_t i = 0; i < n; i++)
                xfer(params[i]);
        }
        else dcHigh();
        txEnd();
    }

    void win(int16_t x0, int16_t y0, int16_t x1, int16_t y1)
    {
        dcLow(); xfer(0x2A); dcHigh();
        x16(x0 + ox); x16(x1 + ox);
        dcLow(); xfer(0x2B); dcHigh();
        x16(y0 + oy); x16(y1 + oy);
    }

    static const uint8_t *glyph5x7(char ch)
    {
        static const uint8_t D0[] = {0x3E, 0x51, 0x49, 0x45, 0x3E};
        static const uint8_t D1[] = {0x00, 0x42, 0x7F, 0x40, 0x00};
        static const uint8_t D2[] = {0x42, 0x61, 0x51, 0x49, 0x46};
        static const uint8_t D3[] = {0x21, 0x41, 0x45, 0x4B, 0x31};
        static const uint8_t D4[] = {0x18, 0x14, 0x12, 0x7F, 0x10};
        static const uint8_t D5[] = {0x27, 0x45, 0x45, 0x45, 0x39};
        static const uint8_t D6[] = {0x3C, 0x4A, 0x49, 0x49, 0x30};
        static const uint8_t D7[] = {0x01, 0x71, 0x09, 0x05, 0x03};
        static const uint8_t D8[] = {0x36, 0x49, 0x49, 0x49, 0x36};
        static const uint8_t D9[] = {0x06, 0x49, 0x49, 0x29, 0x1E};
        static const uint8_t CA[] = {0x7C, 0x12, 0x11, 0x12, 0x7C};
        static const uint8_t CB[] = {0x7F, 0x49, 0x49, 0x49, 0x36};
        static const uint8_t CC[] = {0x3E, 0x41, 0x41, 0x41, 0x22};
        static const uint8_t CD[] = {0x7F, 0x41, 0x41, 0x22, 0x1C};
        static const uint8_t CE[] = {0x7F, 0x49, 0x49, 0x49, 0x41};
        static const uint8_t CF[] = {0x7F, 0x09, 0x09, 0x09, 0x01};
        static const uint8_t CG[] = {0x3E, 0x41, 0x49, 0x49, 0x7A};
        static const uint8_t CH[] = {0x7F, 0x08, 0x08, 0x08, 0x7F};
        static const uint8_t CI[] = {0x00, 0x41, 0x7F, 0x41, 0x00};
        static const uint8_t CJ[] = {0x20, 0x40, 0x41, 0x3F, 0x01};
        static const uint8_t CK[] = {0x7F, 0x08, 0x14, 0x22, 0x41};
        static const uint8_t CL[] = {0x7F, 0x40, 0x40, 0x40, 0x40};
        static const uint8_t CM[] = {0x7F, 0x02, 0x0C, 0x02, 0x7F};
        static const uint8_t CN[] = {0x7F, 0x04, 0x08, 0x10, 0x7F};
        static const uint8_t CO[] = {0x3E, 0x41, 0x41, 0x41, 0x3E};
        static const uint8_t CP[] = {0x7F, 0x09, 0x09, 0x09, 0x06};
        static const uint8_t CQ[] = {0x3E, 0x41, 0x51, 0x21, 0x5E};
        static const uint8_t CR[] = {0x7F, 0x09, 0x19, 0x29, 0x46};
        static const uint8_t CS[] = {0x46, 0x49, 0x49, 0x49, 0x31};
        static const uint8_t CT[] = {0x01, 0x01, 0x7F, 0x01, 0x01};
        static const uint8_t CU[] = {0x3F, 0x40, 0x40, 0x40, 0x3F};
        static const uint8_t CV[] = {0x1F, 0x20, 0x40, 0x20, 0x1F};
        static const uint8_t CW[] = {0x3F, 0x40, 0x38, 0x40, 0x3F};
        static const uint8_t CX[] = {0x63, 0x14, 0x08, 0x14, 0x63};
        static const uint8_t CY[] = {0x07, 0x08, 0x70, 0x08, 0x07};
        static const uint8_t CZ[] = {0x61, 0x51, 0x49, 0x45, 0x43};
        static const uint8_t COLO[] = {0x00, 0x36, 0x36, 0x00, 0x00};
        static const uint8_t DASH[] = {0x08, 0x08, 0x08, 0x08, 0x08};
        static const uint8_t DOT[] = {0x00, 0x60, 0x60, 0x00, 0x00};
        static const uint8_t SL[] = {0x20, 0x10, 0x08, 0x04, 0x02};
        static const uint8_t PCT[] = {0x23, 0x13, 0x08, 0x64, 0x62};
        switch (ch)
        {
            case '0': return D0; case '1': return D1; case '2': return D2;
            case '3': return D3; case '4': return D4; case '5': return D5;
            case '6': return D6; case '7': return D7; case '8': return D8;
            case '9': return D9;
            case 'A': return CA; case 'B': return CB; case 'C': return CC;
            case 'D': return CD; case 'E': return CE; case 'F': return CF;
            case 'G': return CG; case 'H': return CH; case 'I': return CI;
            case 'J': return CJ; case 'K': return CK; case 'L': return CL;
            case 'M': return CM; case 'N': return CN; case 'O': return CO;
            case 'P': return CP; case 'Q': return CQ; case 'R': return CR;
            case 'S': return CS; case 'T': return CT; case 'U': return CU;
            case 'V': return CV; case 'W': return CW; case 'X': return CX;
            case 'Y': return CY; case 'Z': return CZ;
            case ':': return COLO; case '-': return DASH; case '.': return DOT;
            case '/': return SL; case '%': return PCT;
            default: return nullptr;
        }
    }
};

#endif
