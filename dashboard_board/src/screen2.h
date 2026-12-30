/*
   screen2.h - fork 拓展: 副板第二块 80x160 ST7735 IPS 屏 (车载电脑页)
   驱动: 软件 SPI 位操作 (与主屏共享 SCL=18/SDI=23/RES=21, 独立 CS/DC)
   接线 (MiniKIT 丝印):
     屏2 SCL -> I/O18 (与屏1并联)   屏2 SDI -> I/O23 (并联)
     屏2 RES -> I/O21 (并联)         屏2 CS  -> I/O5  (独立)
     屏2 DC  -> I/O2  (独立)         屏2 BLK -> 3V3   VCC -> 5V GND -> GND
   页面: 0=时钟 1=模拟导航 2=倒车雷达 (倒车标志自动切 2, 10 秒无倒车自动回)
*/
#ifndef SCREEN2_H
#define SCREEN2_H

#include <Arduino.h>

#define S2_CS 5
#define S2_DC 2
#define S2_SCK 18
#define S2_MOSI 23

#define S2_W 80
#define S2_H 160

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

class Screen2
{
  public:
    void begin()
    {
        pinMode(S2_CS, OUTPUT);
        pinMode(S2_DC, OUTPUT);
        pinMode(S2_SCK, OUTPUT);
        pinMode(S2_MOSI, OUTPUT);
        digitalWrite(S2_CS, HIGH);
        // RES 与主屏共用 (GPIO21), 主屏 init 已复位过, 这里直接初始化寄存器
        static const uint8_t initSeq[] = {
            0x11, 120, // sleep out + 120ms
            0xB1, 3, 0x05, 0x3C, 0x3C,
            0xB2, 3, 0x05, 0x3C, 0x3C,
            0xB3, 6, 0x05, 0x3C, 0x3C, 0x05, 0x3C, 0x3C,
            0xB4, 1, 0x03,
            0xC0, 3, 0x28, 0x08, 0x05,
            0xC1, 1, 0xC0,
            0xC2, 1, 0x0D,
            0xC3, 1, 0x8A,
            0xC4, 1, 0x8C,
            0xC5, 1, 0x1A,
            0x36, 1, 0x48, // BGR + 旋转方向(与主屏 rotation=1 视觉一致, 不对可改 0x28/0x68/0xE8)
            0x3A, 1, 0x05, // 16bit
            0xE0, 16, 0x04, 0x22, 0x07, 0x0A, 0x2E, 0x30, 0x25, 0x2A, 0x28, 0x26, 0x2E, 0x3A, 0x00, 0x01, 0x03, 0x13,
            0xE1, 16, 0x04, 0x16, 0x06, 0x0D, 0x2D, 0x26, 0x23, 0x27, 0x27, 0x25, 0x2D, 0x3B, 0x00, 0x01, 0x04, 0x13,
            0x21, 0,      // inversion off (IPS 面板)
            0x29, 0,      // display on
        };
        const uint8_t *p = initSeq;
        while (p < initSeq + sizeof(initSeq))
        {
            uint8_t cmd = *p++;
            uint8_t n = *p++;
            writeCmd(cmd);
            for (uint8_t i = 0; i < n; i++)
                writeData8(*p++);
            if (cmd == 0x11)
                delay(120);
        }
        fillScreen(S2_BLACK);
    }

    void fillScreen(uint16_t c)
    {
        setWindow(0, 0, S2_W - 1, S2_H - 1);
        uint32_t n = (uint32_t)S2_W * S2_H;
        writeCmd(0x2C);
        digitalWrite(S2_DC, HIGH);
        digitalWrite(S2_CS, LOW);
        while (n--)
            spi16(c);
        digitalWrite(S2_CS, HIGH);
    }

    void drawPixel(int16_t x, int16_t y, uint16_t c)
    {
        if (x < 0 || y < 0 || x >= S2_W || y >= S2_H)
            return;
        setWindow(x, y, x, y);
        writeCmd(0x2C);
        digitalWrite(S2_DC, HIGH);
        digitalWrite(S2_CS, LOW);
        spi16(c);
        digitalWrite(S2_CS, HIGH);
    }

    void fillRect(int16_t x, int16_t y, int16_t w, int16_t h, uint16_t c)
    {
        if (x < 0) { w += x; x = 0; }
        if (y < 0) { h += y; y = 0; }
        if (x + w > S2_W) w = S2_W - x;
        if (y + h > S2_H) h = S2_H - y;
        if (w <= 0 || h <= 0)
            return;
        setWindow(x, y, x + w - 1, y + h - 1);
        writeCmd(0x2C);
        digitalWrite(S2_DC, HIGH);
        digitalWrite(S2_CS, LOW);
        uint32_t n = (uint32_t)w * h;
        while (n--)
            spi16(c);
        digitalWrite(S2_CS, HIGH);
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

    // 5x7 点阵字符 (仅数字/大写/常用符号, 覆盖时钟/导航页需求)
    void drawChar5x7(int16_t x, int16_t y, char ch, uint16_t c)
    {
        const uint8_t *g = glyph5x7(ch);
        if (!g)
            return;
        for (int col = 0; col < 5; col++)
        {
            uint8_t bits = g[col];
            for (int row = 0; row < 7; row++)
                if (bits & (1 << row))
                    drawPixel(x + col, y + row, c);
        }
    }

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
    void spi16(uint16_t v)
    {
        uint8_t hi = v >> 8, lo = v & 0xFF;
        spi8(hi);
        spi8(lo);
    }
    void spi8(uint8_t v)
    {
        for (uint8_t b = 0; b < 8; b++)
        {
            digitalWrite(S2_SCK, LOW);
            digitalWrite(S2_MOSI, v & 0x80);
            v <<= 1;
            digitalWrite(S2_SCK, HIGH);
        }
        digitalWrite(S2_SCK, LOW);
    }
    void writeCmd(uint8_t c)
    {
        digitalWrite(S2_DC, LOW);
        digitalWrite(S2_CS, LOW);
        spi8(c);
        digitalWrite(S2_CS, HIGH);
    }
    void writeData8(uint8_t d)
    {
        digitalWrite(S2_DC, HIGH);
        digitalWrite(S2_CS, LOW);
        spi8(d);
        digitalWrite(S2_CS, HIGH);
    }
    void setWindow(int16_t x0, int16_t y0, int16_t x1, int16_t y1)
    {
        writeCmd(0x2A);
        digitalWrite(S2_DC, HIGH);
        digitalWrite(S2_CS, LOW);
        spi16(x0); spi16(x1);
        digitalWrite(S2_CS, HIGH);
        writeCmd(0x2B);
        digitalWrite(S2_DC, HIGH);
        digitalWrite(S2_CS, LOW);
        spi16(y0); spi16(y1);
        digitalWrite(S2_CS, HIGH);
    }

    static const uint8_t *glyph5x7(char ch)
    {
        // 列式 5 字节, 每位一行 (低位在上)
        static const uint8_t D0[] PROGMEM = {0x3E, 0x51, 0x49, 0x45, 0x3E};
        static const uint8_t D1[] PROGMEM = {0x00, 0x42, 0x7F, 0x40, 0x00};
        static const uint8_t D2[] PROGMEM = {0x42, 0x61, 0x51, 0x49, 0x46};
        static const uint8_t D3[] PROGMEM = {0x21, 0x41, 0x45, 0x4B, 0x31};
        static const uint8_t D4[] PROGMEM = {0x18, 0x14, 0x12, 0x7F, 0x10};
        static const uint8_t D5[] PROGMEM = {0x27, 0x45, 0x45, 0x45, 0x39};
        static const uint8_t D6[] PROGMEM = {0x3C, 0x4A, 0x49, 0x49, 0x30};
        static const uint8_t D7[] PROGMEM = {0x01, 0x71, 0x09, 0x05, 0x03};
        static const uint8_t D8[] PROGMEM = {0x36, 0x49, 0x49, 0x49, 0x36};
        static const uint8_t D9[] PROGMEM = {0x06, 0x49, 0x49, 0x29, 0x1E};
        static const uint8_t CA[] PROGMEM = {0x7C, 0x12, 0x11, 0x12, 0x7C};
        static const uint8_t CB[] PROGMEM = {0x7F, 0x49, 0x49, 0x49, 0x36};
        static const uint8_t CC[] PROGMEM = {0x3E, 0x41, 0x41, 0x41, 0x22};
        static const uint8_t CD[] PROGMEM = {0x7F, 0x41, 0x41, 0x22, 0x1C};
        static const uint8_t CE[] PROGMEM = {0x7F, 0x49, 0x49, 0x49, 0x41};
        static const uint8_t CF[] PROGMEM = {0x7F, 0x09, 0x09, 0x09, 0x01};
        static const uint8_t CG[] PROGMEM = {0x3E, 0x41, 0x49, 0x49, 0x7A};
        static const uint8_t CH[] PROGMEM = {0x7F, 0x08, 0x08, 0x08, 0x7F};
        static const uint8_t CI[] PROGMEM = {0x00, 0x41, 0x7F, 0x41, 0x00};
        static const uint8_t CJ[] PROGMEM = {0x20, 0x40, 0x41, 0x3F, 0x01};
        static const uint8_t CK[] PROGMEM = {0x7F, 0x08, 0x14, 0x22, 0x41};
        static const uint8_t CL[] PROGMEM = {0x7F, 0x40, 0x40, 0x40, 0x40};
        static const uint8_t CM[] PROGMEM = {0x7F, 0x02, 0x0C, 0x02, 0x7F};
        static const uint8_t CN[] PROGMEM = {0x7F, 0x04, 0x08, 0x10, 0x7F};
        static const uint8_t CO[] PROGMEM = {0x3E, 0x41, 0x41, 0x41, 0x3E};
        static const uint8_t CP[] PROGMEM = {0x7F, 0x09, 0x09, 0x09, 0x06};
        static const uint8_t CQ[] PROGMEM = {0x3E, 0x41, 0x51, 0x21, 0x5E};
        static const uint8_t CR[] PROGMEM = {0x7F, 0x09, 0x19, 0x29, 0x46};
        static const uint8_t CS[] PROGMEM = {0x46, 0x49, 0x49, 0x49, 0x31};
        static const uint8_t CT[] PROGMEM = {0x01, 0x01, 0x7F, 0x01, 0x01};
        static const uint8_t CU[] PROGMEM = {0x3F, 0x40, 0x40, 0x40, 0x3F};
        static const uint8_t CV[] PROGMEM = {0x1F, 0x20, 0x40, 0x20, 0x1F};
        static const uint8_t CW[] PROGMEM = {0x3F, 0x40, 0x38, 0x40, 0x3F};
        static const uint8_t CX[] PROGMEM = {0x63, 0x14, 0x08, 0x14, 0x63};
        static const uint8_t CY[] PROGMEM = {0x07, 0x08, 0x70, 0x08, 0x07};
        static const uint8_t CZ[] PROGMEM = {0x61, 0x51, 0x49, 0x45, 0x43};
        static const uint8_t COLO[] PROGMEM = {0x00, 0x36, 0x36, 0x00, 0x00};
        static const uint8_t DASH[] PROGMEM = {0x08, 0x08, 0x08, 0x08, 0x08};
        static const uint8_t DOT[] PROGMEM = {0x00, 0x60, 0x60, 0x00, 0x00};
        static const uint8_t SL[] PROGMEM = {0x20, 0x10, 0x08, 0x04, 0x02};
        static const uint8_t PCT[] PROGMEM = {0x23, 0x13, 0x08, 0x64, 0x62};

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
