#include "display_ui.h"
#include <math.h>

class LGFX_ST7735 : public lgfx::LGFX_Device {
    lgfx::Panel_ST7735S panel_instance;
    lgfx::Bus_SPI bus_instance;
    lgfx::Light_PWM light_instance;

public:
    LGFX_ST7735() {
        {
            auto cfg = bus_instance.config();
            cfg.spi_host   = SPI2_HOST;
            cfg.spi_mode   = 0;
            cfg.freq_write = TFT_SPI_FREQ;
            cfg.spi_3wire  = false;
            cfg.pin_sclk   = TFT_SCLK;
            cfg.pin_mosi   = TFT_MOSI;
            cfg.pin_miso   = -1;
            cfg.pin_dc     = TFT_DC;
            bus_instance.config(cfg);
            panel_instance.setBus(&bus_instance);
        }
        {
            auto cfg = panel_instance.config();
            cfg.pin_cs        = TFT_CS;
            cfg.pin_rst       = TFT_RST;
            cfg.pin_busy      = -1;
            cfg.panel_width   = TFT_WIDTH;
            cfg.panel_height  = TFT_HEIGHT;
            cfg.memory_width  = TFT_WIDTH;
            cfg.memory_height = TFT_HEIGHT;
            cfg.offset_x      = TFT_OFFSET_X;
            cfg.offset_y      = TFT_OFFSET_Y;
            cfg.readable      = false;
            cfg.invert        = TFT_INVERT;
            cfg.rgb_order     = TFT_RGB_ORDER;
            panel_instance.config(cfg);
        }
        if (TFT_BL >= 0) {
            auto cfg = light_instance.config();
            cfg.pin_bl      = TFT_BL;
            cfg.freq        = 1200;
            cfg.pwm_channel = 7;
            light_instance.config(cfg);
            panel_instance.setLight(&light_instance);
        }
        setPanel(&panel_instance);
    }
};

static LGFX_ST7735 lcd;
static LGFX_Sprite canvas(&lcd);
HoloDisplay display;

// Cyber Prism Neon RGB565 Palette (True Black contrast + vibrant multi-color accents)
static constexpr uint16_t rgb565(uint8_t r, uint8_t g, uint8_t b) {
    return (uint16_t)(((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3));
}

static constexpr uint16_t COLOR_TRUE_BLACK    = rgb565(0, 0, 0);
static constexpr uint16_t COLOR_CARD_BG       = rgb565(18, 23, 42);   // Frosted deep slate
static constexpr uint16_t COLOR_PILL_BG       = rgb565(26, 34, 62);   // Elevated header pill
static constexpr uint16_t COLOR_TEAM_BADGE_BG = rgb565(108, 24, 132); // Vivid neon plum badge
static constexpr uint16_t COLOR_CYAN          = rgb565(0, 240, 255);  // Electric cyan
static constexpr uint16_t COLOR_VIOLET        = rgb565(145, 92, 255); // Neon violet
static constexpr uint16_t COLOR_PINK          = rgb565(255, 56, 144); // Hot neon rose
static constexpr uint16_t COLOR_GOLD          = rgb565(255, 200, 36); // Warm amber gold
static constexpr uint16_t COLOR_MINT          = rgb565(16, 250, 154); // Luminous mint
static constexpr uint16_t COLOR_SOFT_ICE      = rgb565(172, 242, 255);// Pastel aqua white
static constexpr uint16_t COLOR_SOFT_GOLD     = rgb565(255, 224, 150);// Pastel warm cream
static constexpr uint16_t COLOR_CRIMSON       = rgb565(255, 40, 68);  // Vivid emergency red
static constexpr uint16_t COLOR_WHITE         = rgb565(255, 255, 255);
static constexpr uint16_t COLOR_MUTED         = rgb565(148, 166, 200);

static uint16_t lerp565(uint16_t c1, uint16_t c2, uint8_t t) {
    uint8_t r1 = (c1 >> 11) & 0x1F, g1 = (c1 >> 5) & 0x3F, b1 = c1 & 0x1F;
    uint8_t r2 = (c2 >> 11) & 0x1F, g2 = (c2 >> 5) & 0x3F, b2 = c2 & 0x1F;
    uint8_t r = r1 + (((int)r2 - r1) * t) / 255;
    uint8_t g = g1 + (((int)g2 - g1) * t) / 255;
    uint8_t b = b1 + (((int)b2 - b1) * t) / 255;
    return (uint16_t)((r << 11) | (g << 5) | b);
}

static void drawAccentBar(int x, int y, int w) {
    int seg = w / 3;
    canvas.drawFastHLine(x, y, seg, COLOR_CYAN);
    canvas.drawFastHLine(x + seg, y, seg, COLOR_VIOLET);
    canvas.drawFastHLine(x + seg * 2, y, w - seg * 2, COLOR_PINK);
}

static void drawSparkle(int x, int y, uint16_t col, int radius) {
    canvas.drawFastHLine(x - radius, y, radius * 2 + 1, col);
    canvas.drawFastVLine(x, y - radius, radius * 2 + 1, col);
    canvas.drawPixel(x, y, COLOR_WHITE);
}

static void drawAmbientBackdrop(int cx, int cy, uint16_t auraCol, int anim, bool showDust) {
    canvas.fillScreen(COLOR_TRUE_BLACK);
    // Subtle soft ambient backlight halo behind centerpiece
    canvas.fillCircle(cx, cy, 34, lerp565(COLOR_TRUE_BLACK, auraCol, 28));
    canvas.fillCircle(cx, cy, 27, lerp565(COLOR_TRUE_BLACK, auraCol, 52));

    if (!showDust) return;
    static const int8_t dx[6]  = {11, 21, 114, 106, 15, 112};
    static const int8_t dy[6]  = {28, 56, 26,  60,  42, 43};
    static const uint16_t dc[3] = {COLOR_CYAN, COLOR_PINK, COLOR_GOLD};
    for (int i = 0; i < 6; i++) {
        uint8_t pulse = (uint8_t)(120 + 125 * sin((anim * 0.14f) + i * 1.15f));
        uint16_t c = lerp565(COLOR_TRUE_BLACK, dc[i % 3], pulse);
        if (pulse > 205) {
            drawSparkle(dx[i], dy[i], c, 2);
        } else {
            canvas.fillCircle(dx[i], dy[i], 1, c);
        }
    }
}

static std::vector<String> wrapLines(const String& input, size_t maxCharsPerLine) {
    std::vector<String> lines;
    String line;
    String word;

    auto flushWord = [&]() {
        if (word.length() == 0) return;
        while (word.length() > maxCharsPerLine) {
            if (line.length() > 0) {
                lines.push_back(line);
                line = "";
            }
            lines.push_back(word.substring(0, maxCharsPerLine));
            word = word.substring(maxCharsPerLine);
        }
        if (line.length() == 0) {
            line = word;
        } else if (line.length() + 1 + word.length() <= maxCharsPerLine) {
            line += " " + word;
        } else {
            lines.push_back(line);
            line = word;
        }
        word = "";
    };

    for (unsigned int i = 0; i < input.length(); i++) {
        char c = input[i];
        if (c == '\r') continue;
        if (c == '\n') {
            flushWord();
            if (line.length() > 0) {
                lines.push_back(line);
                line = "";
            }
        } else if (c == ' ' || c == '\t') {
            flushWord();
        } else {
            word += c;
        }
    }
    flushWord();
    if (line.length() > 0) {
        lines.push_back(line);
    }
    if (lines.empty()) {
        lines.push_back("");
    }
    return lines;
}

void HoloDisplay::init() {
    if (TFT_BL >= 0) {
        pinMode(TFT_BL, OUTPUT);
        digitalWrite(TFT_BL, HIGH);
    }
    lcd.init();
    lcd.setRotation(0); // 128x160 Portrait
    lcd.setBrightness(255);

    canvas.setColorDepth(16);
    canvas.createSprite(TFT_WIDTH, TFT_HEIGHT);
    canvas.setTextWrap(false);
    canvas.setFont(&fonts::Font0);

    currentState = UI_STATE_BOOT;
    showBootProgress("Booting HoloAI...", 10);
}

void HoloDisplay::setState(UIState state) {
    currentState = state;
    animFrame = 0;
    lastAnimUpdate = 0;
    update();
}

void HoloDisplay::setWifiStatus(bool connected, const String& ip) {
    wifiConnected = connected;
    wifiIp = ip;
}

void HoloDisplay::setAudioLevel(float level) {
    currentAudioLevel = level;
}

void HoloDisplay::showBootProgress(const String& status, int percent) {
    drawAmbientBackdrop(64, 46, COLOR_VIOLET, percent * 2, true);

    // Multi-color prism halo around emblem
    float sweep = (float)percent * 3.6f;
    canvas.fillArc(64, 46, 28, 31, 0.0f, max(15.0f, sweep), COLOR_CYAN);
    canvas.fillArc(64, 46, 23, 25, 180.0f, 180.0f + max(15.0f, sweep * 0.7f), COLOR_PINK);
    canvas.fillSmoothCircle(64, 46, 21, COLOR_CARD_BG);

    canvas.setFont(&fonts::FreeSansBold9pt7b);
    canvas.setTextDatum(MC_DATUM);
    canvas.setTextSize(1);
    canvas.setTextColor(COLOR_WHITE);
    canvas.drawString("Holo", 64, 40);
    canvas.setFont(&fonts::Font0);
    canvas.setTextColor(COLOR_CYAN);
    canvas.drawString("A I   O S", 64, 54);

    canvas.setTextColor(COLOR_MUTED);
    canvas.drawString("ESP32-S3 N16R8", 64, 83);

    String safeStatus = status;
    canvas.setFont(&fonts::Font2);
    if (canvas.textWidth(safeStatus.c_str()) > TFT_WIDTH - 10) {
        canvas.setFont(&fonts::Font0);
        safeStatus = safeStatus.substring(0, 20);
    }
    canvas.setTextColor(COLOR_WHITE);
    canvas.drawString(safeStatus.c_str(), 64, 98);

    // Sleek gradient progress pill (borderless frosted track)
    canvas.fillSmoothRoundRect(16, 114, 96, 8, 4, COLOR_CARD_BG);
    int barW = (percent * 92) / 100;
    if (barW > 4) {
        uint16_t fillCol = (percent < 50) ? COLOR_CYAN : (percent < 85 ? COLOR_VIOLET : COLOR_MINT);
        canvas.fillSmoothRoundRect(18, 116, barW, 4, 2, fillCol);
    }

    canvas.setFont(&fonts::Font0);
    char pctBuf[8];
    snprintf(pctBuf, sizeof(pctBuf), "%d%%", constrain(percent, 0, 100));
    canvas.setTextColor(COLOR_SOFT_ICE);
    canvas.drawString(pctBuf, 64, 131);

    canvas.fillSmoothRoundRect(22, 143, 84, 12, 6, COLOR_TEAM_BADGE_BG);
    canvas.setTextColor(COLOR_WHITE);
    canvas.drawString("AIML T11-T12", 64, 149);

    canvas.pushSprite(0, 0);
}

void HoloDisplay::drawHeader(const char* title, uint16_t headerColor) {
    // Clean minimal header pill (no full-screen hard box line)
    drawSparkle(9, 10, headerColor, 3);

    String safeTitle = String(title).substring(0, 14);
    canvas.setFont(&fonts::Font2);
    if (canvas.textWidth(safeTitle.c_str()) > 80) {
        canvas.setFont(&fonts::Font0);
    }
    canvas.setTextColor(COLOR_WHITE);
    canvas.setTextDatum(ML_DATUM);
    canvas.setTextSize(1);
    canvas.drawString(safeTitle.c_str(), 16, 10);

    // Right status indicator pill
    uint16_t statusDot = wifiConnected ? COLOR_MINT : COLOR_CRIMSON;
    canvas.fillSmoothRoundRect(TFT_WIDTH - 24, 4, 20, 12, 6, COLOR_PILL_BG);
    canvas.fillSmoothCircle(TFT_WIDTH - 14, 10, 4, lerp565(COLOR_PILL_BG, statusDot, 90));
    canvas.fillSmoothCircle(TFT_WIDTH - 14, 10, 2, statusDot);
}

void HoloDisplay::drawFooter(const char* leftText, const char* rightText, uint16_t color, bool showDot) {
    canvas.fillRect(0, TFT_HEIGHT - 14, TFT_WIDTH, 14, COLOR_TRUE_BLACK);
    drawAccentBar(12, TFT_HEIGHT - 14, TFT_WIDTH - 24);

    int textStartX = 8;
    if (showDot) {
        canvas.fillCircle(10, TFT_HEIGHT - 7, 2, color);
        textStartX = 16;
    }

    canvas.setFont(&fonts::Font0);
    canvas.setTextColor(color);
    canvas.setTextSize(1);
    canvas.setTextDatum(ML_DATUM);
    canvas.drawString(leftText, textStartX, TFT_HEIGHT - 7);

    canvas.setTextColor(COLOR_MUTED);
    canvas.setTextDatum(MR_DATUM);
    canvas.drawString(rightText, TFT_WIDTH - 8, TFT_HEIGHT - 7);
}

void HoloDisplay::drawCyberEyes(int centerX, int centerY, bool blinking, float lookAngle) {
    // Multi-color sweeping holographic ring + orbiting light node
    float r1 = fmodf(animFrame * 4.0f, 360.0f);
    float r2 = fmodf(360.0f - animFrame * 2.5f, 360.0f);
    canvas.fillArc(centerX, centerY, 21, 24, r1, r1 + 100.0f, COLOR_CYAN);
    canvas.fillArc(centerX, centerY, 21, 24, r1 + 125.0f, r1 + 225.0f, COLOR_PINK);
    canvas.fillArc(centerX, centerY, 21, 24, r1 + 245.0f, r1 + 335.0f, COLOR_GOLD);
    canvas.fillArc(centerX, centerY, 25, 26, r2, r2 + 80.0f, COLOR_VIOLET);

    // Orbiting satellite glow dot
    float orbRad = r1 * 0.0174533f;
    int satX = centerX + (int)(cos(orbRad) * 26.0f);
    int satY = centerY + (int)(sin(orbRad) * 26.0f);
    canvas.fillSmoothCircle(satX, satY, 2, COLOR_WHITE);

    // Smooth dark inner orb backdrop
    canvas.fillSmoothCircle(centerX, centerY, 19, rgb565(10, 14, 28));

    // Cute smooth rounded Holo eyes inside the portal
    int eyeSpacing = 8;
    int eyeW = 7;
    int eyeH = blinking ? 2 : 11;
    int eyeR = blinking ? 1 : 3;
    int eyeY = centerY - 2;
    int leftX = centerX - eyeSpacing;
    int rightX = centerX + eyeSpacing;

    int lookX = blinking ? 0 : (int)(sin(lookAngle) * 2.0f);
    int lookY = blinking ? 0 : (int)(cos(lookAngle * 0.6f) * 1.5f);

    canvas.fillSmoothRoundRect(leftX - eyeW / 2 + lookX, eyeY - eyeH / 2 + lookY, eyeW, eyeH, eyeR, COLOR_CYAN);
    canvas.fillSmoothRoundRect(rightX - eyeW / 2 + lookX, eyeY - eyeH / 2 + lookY, eyeW, eyeH, eyeR, COLOR_CYAN);

    if (!blinking) {
        canvas.fillCircle(leftX + lookX - 1, eyeY + lookY - 2, 1, COLOR_WHITE);
        canvas.fillCircle(rightX + lookX - 1, eyeY + lookY - 2, 1, COLOR_WHITE);
    }

    // Subtle animated 5-dot soundwave smile
    for (int i = -2; i <= 2; i++) {
        uint8_t b = (uint8_t)(130 + 120 * sin(animFrame * 0.22f + i * 0.7f));
        int dy = (abs(i) == 2) ? -1 : 0;
        canvas.drawPixel(centerX + i * 3, centerY + 9 + dy, lerp565(COLOR_CARD_BG, COLOR_SOFT_ICE, b));
    }
}

void HoloDisplay::renderIdleScreen() {
    drawAmbientBackdrop(64, 43, COLOR_VIOLET, animFrame, true);

    // 1. Minimal Modern Top Bar (Two-tone brand title + live mode chip)
    drawSparkle(8, 9, COLOR_CYAN, 2);
    canvas.setFont(&fonts::Font2);
    canvas.setTextDatum(ML_DATUM);
    canvas.setTextSize(1);
    canvas.setTextColor(COLOR_WHITE);
    canvas.drawString("Holo", 14, 9);
    int wHolo = canvas.textWidth("Holo");
    canvas.setTextColor(COLOR_CYAN);
    canvas.drawString("AI", 14 + wHolo + 1, 9);

    // Status pill on top-right
    uint16_t dotCol = wifiConnected ? COLOR_MINT : COLOR_CRIMSON;
    canvas.fillSmoothRoundRect(74, 3, 50, 12, 6, COLOR_PILL_BG);
    canvas.fillSmoothCircle(81, 9, 2, dotCol);
    canvas.setFont(&fonts::Font0);
    canvas.setTextDatum(MC_DATUM);
    canvas.setTextColor(COLOR_SOFT_ICE);
#ifdef HOLO_OFFLINE_SR
    canvas.drawString("ESP-SR", 104, 9);
#else
    canvas.drawString(wifiConnected ? "ONLINE" : "WIFI", 104, 9);
#endif

    // 2. Holographic Energy Portal Mascot
    bool blinking = (animFrame % 112 >= 106);
    float lookAngle = (float)animFrame * 0.055f;
    drawCyberEyes(64, 43, blinking, lookAngle);

    // 3. Clean Wake Cue
    canvas.setFont(&fonts::Font0);
    canvas.setTextDatum(MC_DATUM);
    canvas.setTextColor(COLOR_SOFT_ICE);
#ifdef HOLO_OFFLINE_SR
    canvas.drawString("Say 'Hi ESP' or BOOT", 64, 73);
#else
    canvas.drawString("Speak or Press BOOT", 64, 73);
#endif

    // 4. Frosted Team Showcase Card (borderless + multi-color top light bar + Font2 names)
    canvas.fillSmoothRoundRect(6, 79, 116, 78, 9, COLOR_CARD_BG);
    drawAccentBar(16, 79, 96);

    canvas.setFont(&fonts::Font0);
    canvas.setTextDatum(MC_DATUM);
    canvas.setTextColor(COLOR_GOLD);
    canvas.drawString("MADE BY", 64, 85);

    canvas.setFont(&fonts::Font2);
    canvas.setTextDatum(TC_DATUM);
    canvas.setTextColor(COLOR_WHITE);
    canvas.drawString("Viksit Garg", 64, 89);
    canvas.setTextColor(COLOR_SOFT_ICE);
    canvas.drawString("Harsh Jain", 64, 102);
    canvas.setTextColor(COLOR_WHITE);
    canvas.drawString("Jyoti Gupta", 64, 114);
    canvas.setTextColor(COLOR_SOFT_GOLD);
    canvas.drawString("Yash Jangra", 64, 127);

    // Class / batch pill badge
    canvas.fillSmoothRoundRect(20, 144, 88, 11, 5, COLOR_TEAM_BADGE_BG);
    canvas.setFont(&fonts::Font0);
    canvas.setTextDatum(MC_DATUM);
    canvas.setTextColor(COLOR_WHITE);
    canvas.drawString("AIML T11-T12", 64, 149);
}

void HoloDisplay::renderListeningScreen() {
    drawAmbientBackdrop(64, 44, COLOR_MINT, animFrame, true);
    drawHeader("Listening", COLOR_MINT);

    // Smooth pulsing sonar waves
    int ripple = (animFrame * 2) % 24;
    canvas.drawCircle(64, 44, 14 + ripple, lerp565(COLOR_MINT, COLOR_TRUE_BLACK, ripple * 10));
    canvas.drawCircle(64, 44, 14 + ((ripple + 12) % 24), lerp565(COLOR_CYAN, COLOR_TRUE_BLACK, ((ripple + 12) % 24) * 10));

    // Glowing mic orb
    canvas.fillSmoothCircle(64, 44, 15, COLOR_CARD_BG);
    canvas.fillSmoothRoundRect(59, 34, 10, 14, 5, COLOR_MINT);
    canvas.drawArc(64, 44, 8, 9, 20.0f, 160.0f, COLOR_CYAN);
    canvas.drawFastVLine(64, 53, 4, COLOR_MINT);
    canvas.drawFastHLine(59, 57, 10, COLOR_MINT);

    smoothedAudioLevel = (smoothedAudioLevel * 0.6f) + (currentAudioLevel * 0.4f);

    // 11-bar multi-color frosted equalizer card
    canvas.fillSmoothRoundRect(8, 67, 112, 55, 8, COLOR_CARD_BG);
    drawAccentBar(18, 67, 92);

    const int barCount = 11;
    const int barW = 6;
    const int gap = 3;
    const int startX = 64 - ((barCount * barW + (barCount - 1) * gap) / 2);
    const int baseY = 115;
    const int maxH = 40;

    for (int i = 0; i < barCount; i++) {
        float env = 1.0f - (abs(i - 5) * 0.08f);
        float wave = sin((animFrame * 0.35f) + (i * 0.8f));
        int h = (int)(smoothedAudioLevel * maxH * env * (0.65f + 0.35f * wave));
        if (h < 4) h = 4;
        if (h > maxH) h = maxH;

        int x = startX + i * (barW + gap);
        int y = baseY - h;
        uint16_t barCol = (i % 2 == 0) ? COLOR_MINT : COLOR_CYAN;
        canvas.fillSmoothRoundRect(x, y, barW, h, 3, barCol);
    }

    canvas.setFont(&fonts::Font2);
    canvas.setTextDatum(MC_DATUM);
    canvas.setTextColor(COLOR_WHITE);
    canvas.drawString("Speak Now", 64, 134);

    drawFooter("MIC ACTIVE", "INMP441", COLOR_MINT, true);
}

void HoloDisplay::renderProcessingScreen() {
    drawAmbientBackdrop(64, 72, COLOR_VIOLET, animFrame, true);
    drawHeader("Thinking", COLOR_GOLD);

    int centerX = 64;
    int centerY = 72;

    float a1 = fmodf(animFrame * 6.5f, 360.0f);
    float a2 = fmodf(360.0f - animFrame * 4.5f, 360.0f);
    canvas.fillArc(centerX, centerY, 27, 30, a1, a1 + 100.0f, COLOR_CYAN);
    canvas.fillArc(centerX, centerY, 27, 30, a1 + 180.0f, a1 + 280.0f, COLOR_PINK);
    canvas.fillArc(centerX, centerY, 19, 22, a2, a2 + 125.0f, COLOR_GOLD);
    canvas.fillArc(centerX, centerY, 19, 22, a2 + 180.0f, a2 + 305.0f, COLOR_VIOLET);

    int coreR = 7 + (int)(sin(animFrame * 0.25f) * 2.5f);
    canvas.fillSmoothCircle(centerX, centerY, coreR + 4, lerp565(COLOR_TRUE_BLACK, COLOR_CYAN, 80));
    canvas.fillSmoothCircle(centerX, centerY, coreR, COLOR_WHITE);

    const char* thinkingLabels[4] = {"Thinking", "Thinking.", "Thinking..", "Thinking..."};
    int dotIdx = (animFrame / 8) % 4;
    canvas.setFont(&fonts::Font2);
    canvas.setTextDatum(MC_DATUM);
    canvas.setTextColor(COLOR_WHITE);
    canvas.drawString(thinkingLabels[dotIdx], 64, 122);

#ifdef HOLO_OFFLINE_SR
    drawFooter("ESP-SR", "ON-CHIP AI", COLOR_GOLD, true);
#else
    drawFooter("CLOUD AI", "GEMINI", COLOR_GOLD, true);
#endif
}

void HoloDisplay::buildResponsePages(const String& text) {
    responsePages.clear();
    // 105px usable inner width / 6px per glyph = 17 chars/line; 9 lines per page
    std::vector<String> allLines = wrapLines(text, 17);
    const size_t linesPerPage = 9;
    for (size_t i = 0; i < allLines.size(); i += linesPerPage) {
        std::vector<String> page;
        for (size_t j = i; j < min(i + linesPerPage, allLines.size()); j++) {
            page.push_back(allLines[j]);
        }
        responsePages.push_back(page);
    }
    if (responsePages.empty()) {
        responsePages.push_back({""});
    }
    currentPage = 0;
    pageSwitchTimer = millis();
}

unsigned long HoloDisplay::getResponseHoldDurationMs() const {
    unsigned long pagesMs = (unsigned long)responsePages.size() * RESPONSE_PAGE_MS;
    return max((unsigned long)RESPONSE_HOLD_MS, pagesMs);
}

void HoloDisplay::showResponse(const String& title, const String& text) {
    responseTitle = title;
    responseText = text;
    buildResponsePages(text);
    setState(UI_STATE_RESPONSE);
}

void HoloDisplay::renderResponseScreen() {
    if (responsePages.size() > 1 && (millis() - pageSwitchTimer >= RESPONSE_PAGE_MS)) {
        pageSwitchTimer = millis();
        currentPage = (currentPage + 1) % responsePages.size();
    }

    drawAmbientBackdrop(64, 78, COLOR_CYAN, animFrame, false);
    drawHeader(responseTitle.c_str(), COLOR_CYAN);

    // Borderless frosted answer card with multi-color top accent
    canvas.fillSmoothRoundRect(5, 22, TFT_WIDTH - 10, 118, 9, COLOR_CARD_BG);
    drawAccentBar(15, 22, TFT_WIDTH - 30);

    canvas.setFont(&fonts::Font0);
    canvas.setTextColor(COLOR_WHITE);
    canvas.setTextSize(1);
    canvas.setTextDatum(TL_DATUM);

    const auto& lines = responsePages[currentPage];
    for (size_t i = 0; i < lines.size(); i++) {
        canvas.drawString(lines[i].c_str(), 12, 30 + (int)i * 11);
    }

    if (responsePages.size() > 1) {
        int dotsStartX = 64 - (((int)responsePages.size() * 8) / 2);
        for (size_t p = 0; p < responsePages.size(); p++) {
            uint16_t dotCol = (p == currentPage) ? COLOR_CYAN : COLOR_PILL_BG;
            canvas.fillCircle(dotsStartX + (int)p * 8 + 3, 134, 2, dotCol);
        }
        char pageBuf[16];
        snprintf(pageBuf, sizeof(pageBuf), "PAGE %u/%u", (unsigned)(currentPage + 1), (unsigned)responsePages.size());
        drawFooter(pageBuf, "HoloAI", COLOR_CYAN, true);
    } else {
        drawFooter("COMPLETE", "HoloAI", COLOR_CYAN, true);
    }
}

void HoloDisplay::triggerAlert(const String& title, const String& text) {
    responseTitle = title;
    alertMessage = text;
    setState(UI_STATE_ALERT);
}

void HoloDisplay::renderAlertScreen() {
    bool flash = (animFrame % 12 < 6);
    canvas.fillScreen(flash ? rgb565(36, 4, 12) : COLOR_TRUE_BLACK);

    uint16_t pulseCol = flash ? COLOR_WHITE : COLOR_CRIMSON;
    canvas.fillCircle(64, 42, 26, lerp565(COLOR_TRUE_BLACK, COLOR_CRIMSON, flash ? 110 : 50));

    int cx = 64, cy = 42;
    canvas.fillTriangle(cx, cy - 20, cx - 22, cy + 16, cx + 22, cy + 16, COLOR_CRIMSON);
    canvas.fillTriangle(cx, cy - 14, cx - 15, cy + 12, cx + 15, cy + 12, COLOR_TRUE_BLACK);
    canvas.fillRect(cx - 2, cy - 7, 4, 10, pulseCol);
    canvas.fillCircle(cx, cy + 8, 2, pulseCol);

    canvas.setFont(&fonts::FreeSansBold9pt7b);
    canvas.setTextDatum(MC_DATUM);
    canvas.setTextColor(pulseCol);
    canvas.drawString("ALERT!", 64, 78);

    canvas.setFont(&fonts::Font0);
    canvas.fillSmoothRoundRect(8, 94, TFT_WIDTH - 16, 40, 8, rgb565(42, 10, 18));
    std::vector<String> wrapped = wrapLines(alertMessage, 18);
    canvas.setTextColor(COLOR_WHITE);
    for (size_t i = 0; i < min((size_t)2, wrapped.size()); i++) {
        canvas.drawString(wrapped[i].c_str(), 64, 107 + (int)i * 12);
    }

    drawFooter("! EMERGENCY !", "HOLO/SEC", pulseCol, false);
}

void HoloDisplay::update() {
    unsigned long now = millis();
    if (lastAnimUpdate != 0 && (now - lastAnimUpdate < 33)) return; // ~30 FPS throttle
    lastAnimUpdate = now;
    animFrame++;

    switch (currentState) {
        case UI_STATE_IDLE:
            renderIdleScreen();
            break;
        case UI_STATE_LISTENING:
            renderListeningScreen();
            break;
        case UI_STATE_PROCESSING:
            renderProcessingScreen();
            break;
        case UI_STATE_RESPONSE:
            renderResponseScreen();
            break;
        case UI_STATE_ALERT:
            renderAlertScreen();
            break;
        case UI_STATE_BOOT:
        default:
            return;
    }

    canvas.pushSprite(0, 0);
}
