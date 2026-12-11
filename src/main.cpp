#include <Arduino.h>
#include <Wire.h>
#include <BLEDevice.h>
#include <BLEUtils.h>
#include <BLEServer.h>
#include "BLE2902.h"
#include "BLEHIDDevice.h"
#include "HIDTypes.h"
#include "TouchDrvCSTXXX.hpp"
#include "SensorQMI8658.hpp"
#include <Arduino_GFX_Library.h>

#define BLACK   0x0000
#define WHITE   0xFFFF
#define RED     0xF800
#define GREEN   0x07E0
#define CYAN    0x07FF
#define YELLOW  0xFFE0
#define ORANGE  0xFD20

#define I2C_SDA   21
#define I2C_SCL   22
#define TOUCH_INT 7
#define TOUCH_RST 23
#define PWR_EN    3

// T-QT-C6 正確螢幕 SPI 腳位 (GC9107)
#define TFT_BL    2
#define TFT_CS    10
#define TFT_DC    19
#define TFT_RST   20
#define TFT_SCLK  14
#define TFT_MOSI  15

Arduino_DataBus *bus = new Arduino_ESP32SPI(TFT_DC, TFT_CS, TFT_SCLK, TFT_MOSI, GFX_NOT_DEFINED);
Arduino_GFX *gfx = new Arduino_GC9107(bus, TFT_RST, 0, true);

TouchDrvCSTXXX touch;
SensorQMI8658 qmi;
bool hasQMI = false;

BLEHIDDevice* hid;
BLECharacteristic* inputKeyboard;
BLECharacteristic* inputMouse;
bool deviceConnected = false, lastConnState = false;
bool pointerMode = false;
unsigned long lastActivity = 0;
bool screenOn = true;

const uint8_t hidReportDescriptor[] = {
    0x05, 0x01, 0x09, 0x06, 0xA1, 0x01, 0x85, 0x01,
    0x05, 0x07, 0x19, 0xE0, 0x29, 0xE7, 0x15, 0x00, 0x25, 0x01,
    0x75, 0x01, 0x95, 0x08, 0x81, 0x02, 0x95, 0x01, 0x75, 0x08, 0x81, 0x01,
    0x95, 0x06, 0x75, 0x08, 0x15, 0x00, 0x25, 0x65, 0x05, 0x07, 0x19, 0x00, 0x29, 0x65, 0x81, 0x00, 0xC0,
    0x05, 0x01, 0x09, 0x02, 0xA1, 0x01, 0x85, 0x02, 0x09, 0x01, 0xA1, 0x00,
    0x05, 0x09, 0x19, 0x01, 0x29, 0x03, 0x15, 0x00, 0x25, 0x01, 0x95, 0x03, 0x75, 0x01, 0x81, 0x02,
    0x95, 0x01, 0x75, 0x05, 0x81, 0x01, 0x05, 0x01, 0x09, 0x30, 0x09, 0x31, 0x09, 0x38,
    0x15, 0x81, 0x25, 0x7F, 0x75, 0x08, 0x95, 0x03, 0x81, 0x06, 0xC0, 0xC0
};

void wakeScreen() {
    lastActivity = millis();
    if (!screenOn) { digitalWrite(TFT_BL, HIGH); screenOn = true; }
}

void drawUI(const char* txt, uint16_t col) {
    wakeScreen();
    gfx->fillScreen(BLACK);
    gfx->fillRoundRect(6, 6, 116, 24, 6, !deviceConnected ? RED : (pointerMode ? ORANGE : 0x03EF));
    gfx->setTextColor(WHITE); gfx->setTextSize(1); gfx->setCursor(16, 14);
    gfx->print(!deviceConnected ? "Waiting BLE..." : (pointerMode ? "MODE: POINTER" : "MODE: D-PAD"));

    gfx->drawRoundRect(6, 38, 116, 56, 8, col);
    gfx->setTextColor(col); gfx->setTextSize(2);
    int16_t x1, y1; uint16_t w, h;
    gfx->getTextBounds(txt, 0, 0, &x1, &y1, &w, &h);
    gfx->setCursor((128 - w) / 2, 58); gfx->print(txt);

    gfx->setTextColor(0x7BEF); gfx->setTextSize(1); gfx->setCursor(10, 106);
    gfx->print(hasQMI ? "2xTap:Switch Mode" : "IMU:Check Backplate");
}

class MyServerCallbacks : public BLEServerCallbacks {
    void onConnect(BLEServer* s) { deviceConnected = true; }
    void onDisconnect(BLEServer* s) { deviceConnected = false; s->getAdvertising()->start(); }
};

void sendKey(uint8_t k, const char* lbl, uint16_t col) {
    if (!deviceConnected) return;
    uint8_t r[8] = {0, 0, k, 0, 0, 0, 0, 0}, e[8] = {0};
    inputKeyboard->setValue(r, 8); inputKeyboard->notify(); delay(12);
    inputKeyboard->setValue(e, 8); inputKeyboard->notify();
    drawUI(lbl, col);
}

void sendMouse(uint8_t b, int8_t dx, int8_t dy, int8_t wh) {
    if (!deviceConnected) return;
    uint8_t r[4] = {b, (uint8_t)dx, (uint8_t)dy, (uint8_t)wh};
    inputMouse->setValue(r, 4); inputMouse->notify();
}

bool isTouching = false, acted = false, scrolling = false;
int16_t sx = 0, sy = 0, lx = 0, ly = 0;
unsigned long tStart = 0, tLastTap = 0, tRep = 0;
uint8_t dirKey = 0;
const char* dirLbl = "";

void setup() {
    pinMode(PWR_EN, OUTPUT); digitalWrite(PWR_EN, HIGH);
    pinMode(TFT_BL, OUTPUT); digitalWrite(TFT_BL, HIGH);

    Wire.begin(I2C_SDA, I2C_SCL);
    touch.setPins(TOUCH_RST, TOUCH_INT);
    if (touch.begin(Wire, CST816_SLAVE_ADDRESS, I2C_SDA, I2C_SCL)) touch.disableAutoSleep();

    if (qmi.begin(Wire, QMI8658_L_SLAVE_ADDRESS, I2C_SDA, I2C_SCL) ||
        qmi.begin(Wire, QMI8658_H_SLAVE_ADDRESS, I2C_SDA, I2C_SCL)) {
        qmi.configGyroscope(SensorQMI8658::GYR_RANGE_512DPS, SensorQMI8658::GYR_ODR_112_1Hz);
        qmi.enableGyroscope();
        hasQMI = true;
    }

    gfx->begin();
    drawUI("READY", CYAN);

    BLEDevice::init("T-QT-C6 Remote");
    BLEServer* pServer = BLEDevice::createServer();
    pServer->setCallbacks(new MyServerCallbacks());
    hid = new BLEHIDDevice(pServer);
    inputKeyboard = hid->inputReport(1);
    inputMouse = hid->inputReport(2);
    hid->manufacturer()->setValue("LilyGO");
    hid->pnp(0x02, 0xe502, 0xa111, 0x0210);
    hid->hidInfo(0x00, 0x01);
    BLESecurity* pSec = new BLESecurity();
    pSec->setAuthenticationMode(ESP_LE_AUTH_BOND);
    hid->reportMap((uint8_t*)hidReportDescriptor, sizeof(hidReportDescriptor));
    hid->startServices();
    BLEAdvertising* pAdv = pServer->getAdvertising();
    pAdv->setAppearance(HID_KEYBOARD);
    pAdv->addServiceUUID(hid->hidService()->getUUID());
    pAdv->start();
    hid->setBatteryLevel(100);
}

void loop() {
    unsigned long now = millis();
    if (deviceConnected != lastConnState) {
        lastConnState = deviceConnected;
        drawUI(deviceConnected ? "READY" : "OFFLINE", deviceConnected ? GREEN : RED);
    }
    if (screenOn && (now - lastActivity > 10000)) { digitalWrite(TFT_BL, LOW); screenOn = false; }

    int16_t tx[2], ty[2];
    uint8_t touched = touch.getPoint(tx, ty, 2);

    if (touched > 0 && !isTouching) {
        wakeScreen(); isTouching = true;
        sx = lx = tx[0]; sy = ly = ty[0];
        tStart = now; acted = false; scrolling = false; dirKey = 0;
    } else if (touched > 0 && isTouching) {
        int16_t stepY = ty[0] - ly;
        lx = tx[0]; ly = ty[0];
        int16_t dx = lx - sx, dy = ly - sy;

        if (!pointerMode) {
            if (!acted && (abs(dx) > 14 || abs(dy) > 14)) {
                if (abs(dx) > abs(dy)) { dirKey = dx > 0 ? 0x4F : 0x50; dirLbl = dx > 0 ? "RIGHT >" : "< LEFT"; }
                else { dirKey = dy > 0 ? 0x51 : 0x52; dirLbl = dy > 0 ? "DOWN v" : "UP ^"; }
                sendKey(dirKey, dirLbl, CYAN); acted = true; tRep = now + 250;
            } else if (acted && dirKey && (now - tRep > 140)) {
                sendKey(dirKey, dirLbl, CYAN); tRep = now;
            } else if (!acted && (now - tStart > 450) && abs(dx) < 12 && abs(dy) < 12) {
                sendKey(0x29, "BACK", YELLOW); acted = true;
            }
        } else {
            if (!scrolling && abs(dy) > 18 && abs(dy) > abs(dx) * 1.5) {
                scrolling = true; acted = true;
                drawUI(dy > 0 ? "SCROLL v" : "SCROLL ^", ORANGE);
            }
            if (scrolling) {
                if (abs(stepY) >= 4) { sendMouse(0, 0, 0, stepY > 0 ? -2 : 2); lastActivity = now; }
            } else if (!acted && (now - tStart > 450) && abs(dx) < 12 && abs(dy) < 12) {
                sendKey(0x29, "BACK", YELLOW); acted = true;
            } else if (now - tStart > 60 && hasQMI) {
                IMUdata gyr;
                if (qmi.getGyroscope(gyr.x, gyr.y, gyr.z)) {
                    float mx = -gyr.z * 0.35, my = -gyr.x * 0.35;
                    if (abs(mx) > 1.0 || abs(my) > 1.0) {
                        sendMouse(0, (int8_t)mx, (int8_t)my, 0); acted = true; lastActivity = now;
                    }
                }
            }
        }
    } else if (touched == 0 && isTouching) {
        isTouching = false;
        if (!acted && (now - tStart < 300)) {
            if (now - tLastTap < 320) {
                pointerMode = !pointerMode;
                drawUI(pointerMode ? "AIR MOUSE" : "D-PAD", pointerMode ? ORANGE : CYAN);
                tLastTap = 0;
            } else {
                if (pointerMode) { sendMouse(1, 0, 0, 0); delay(15); sendMouse(0, 0, 0, 0); drawUI("CLICK", ORANGE); }
                else sendKey(0x28, "OK", GREEN);
                tLastTap = now;
            }
        }
    }
    delay(8);
}
