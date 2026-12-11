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

// RGB565 顏色定義
#define BLACK   0x0000
#define WHITE   0xFFFF
#define RED     0xF800
#define GREEN   0x07E0
#define CYAN    0x07FF
#define YELLOW  0xFFE0
#define ORANGE  0xFD20

// 觸控 I2C 腳位 (Wire)
#define I2C_SDA     21
#define I2C_SCL     22
#define TOUCH_INT   7
#define TOUCH_RST   23

// 背板 IMU I2C 腳位 (Wire1) 與電源控制
#define IMU_SDA     5
#define IMU_SCL     6
#define PWR_EN      3

// LILYGO T-QT-C6 官方螢幕 SPI 腳位 (GC9107)
#define TFT_BL      2
#define TFT_CS      14
#define TFT_DC      15
#define TFT_RST     20
#define TFT_SCLK    19
#define TFT_MOSI    18

Arduino_DataBus *bus = new Arduino_ESP32SPI(TFT_DC, TFT_CS, TFT_SCLK, TFT_MOSI, GFX_NOT_DEFINED);
Arduino_GFX *gfx = new Arduino_GC9107(bus, TFT_RST, 0, true);

TouchDrvCSTXXX touch;
SensorQMI8658 qmi;
bool hasQMI = false;

BLEHIDDevice* hid;
BLECharacteristic* inputKeyboard;
BLECharacteristic* inputMouse;
bool deviceConnected = false;
bool lastConnState = false;

bool pointerMode = false;
const float GYRO_SENSITIVITY = 0.35; // 調高少少指針靈敏度

unsigned long lastActivityTime = 0;
bool screenOn = true;
const unsigned long SCREEN_TIMEOUT = 10000;

const uint8_t hidReportDescriptor[] = {
    0x05, 0x01, 0x09, 0x06, 0xA1, 0x01, 0x85, 0x01,
    0x05, 0x07, 0x19, 0xE0, 0x29, 0xE7, 0x15, 0x00, 0x25, 0x01,
    0x75, 0x01, 0x95, 0x08, 0x81, 0x02,
    0x95, 0x01, 0x75, 0x08, 0x81, 0x01,
    0x95, 0x06, 0x75, 0x08, 0x15, 0x00, 0x25, 0x65,
    0x05, 0x07, 0x19, 0x00, 0x29, 0x65, 0x81, 0x00,
    0xC0,
    0x05, 0x01, 0x09, 0x02, 0xA1, 0x01, 0x85, 0x02,
    0x09, 0x01, 0xA1, 0x00,
    0x05, 0x09, 0x19, 0x01, 0x29, 0x03, 0x15, 0x00, 0x25, 0x01,
    0x95, 0x03, 0x75, 0x01, 0x81, 0x02,
    0x95, 0x01, 0x75, 0x05, 0x81, 0x01,
    0x05, 0x01, 0x09, 0x30, 0x09, 0x31, 0x09, 0x38, 0x15, 0x81, 0x25, 0x7F,
    0x75, 0x08, 0x95, 0x03, 0x81, 0x06,
    0xC0, 0xC0
};

void wakeScreen() {
    lastActivityTime = millis();
    if (!screenOn) {
        digitalWrite(TFT_BL, HIGH);
        screenOn = true;
    }
}

void drawUI(const char* actionText, uint16_t accentColor) {
    wakeScreen();
    gfx->fillScreen(BLACK);

    uint16_t headerColor = !deviceConnected ? 0x8000 : (pointerMode ? 0xFD20 : 0x03EF);
    gfx->fillRoundRect(8, 8, 112, 24, 6, headerColor);
    gfx->setTextColor(WHITE);
    gfx->setTextSize(1);
    gfx->setCursor(16, 16);
    if (!deviceConnected) {
        gfx->print("Waiting BLE...");
    } else {
        gfx->print(pointerMode ? "MODE: POINTER" : "MODE: D-PAD");
    }

    gfx->drawRoundRect(8, 40, 112, 56, 10, accentColor);
    gfx->setTextColor(accentColor);
    gfx->setTextSize(2);
    int16_t x1, y1;
    uint16_t w, h;
    gfx->getTextBounds(actionText, 0, 0, &x1, &y1, &w, &h);
    gfx->setCursor((128 - w) / 2, 60);
    gfx->print(actionText);

    gfx->setTextColor(0x7BEF);
    gfx->setTextSize(1);
    gfx->setCursor(10, 108);
    gfx->print(hasQMI ? "2xTap:Switch Mode" : "IMU: Not Found");
}

class MyServerCallbacks : public BLEServerCallbacks {
    void onConnect(BLEServer* pServer) { deviceConnected = true; }
    void onDisconnect(BLEServer* pServer) {
        deviceConnected = false;
        pServer->getAdvertising()->start();
    }
};

void sendKey(uint8_t keycode, const char* label, uint16_t color) {
    if (!deviceConnected) return;
    uint8_t report[8] = {0, 0, keycode, 0, 0, 0, 0, 0};
    inputKeyboard->setValue(report, sizeof(report));
    inputKeyboard->notify();
    delay(12);
    uint8_t empty[8] = {0};
    inputKeyboard->setValue(empty, sizeof(empty));
    inputKeyboard->notify();
    drawUI(label, color);
}

void sendMouseReport(uint8_t buttons, int8_t dx, int8_t dy, int8_t wheel) {
    if (!deviceConnected) return;
    uint8_t report[4] = {buttons, (uint8_t)dx, (uint8_t)dy, (uint8_t)wheel};
    inputMouse->setValue(report, sizeof(report));
    inputMouse->notify();
}

void sendMouseClick() {
    if (!deviceConnected) return;
    sendMouseReport(0x01, 0, 0, 0);
    delay(15);
    sendMouseReport(0x00, 0, 0, 0);
    drawUI("CLICK", ORANGE);
}

bool isTouching = false;
int16_t startX = 0, startY = 0, lastX = 0, lastY = 0;
unsigned long touchStartTime = 0;
unsigned long lastTapTime = 0;
unsigned long lastRepeatTime = 0;
bool actionTriggered = false;
bool isScrolling = false;
uint8_t activeDirKey = 0;
const char* activeDirLabel = "";

const int SWIPE_THRESHOLD = 14;

void setup() {
    Serial.begin(115200);

    pinMode(PWR_EN, OUTPUT);
    digitalWrite(PWR_EN, HIGH);
    pinMode(TFT_BL, OUTPUT);
    digitalWrite(TFT_BL, HIGH);

    // 1. 初始化觸控 I2C (Wire: 21/22)
    Wire.begin(I2C_SDA, I2C_SCL);
    touch.setPins(TOUCH_RST, TOUCH_INT);
    if (touch.begin(Wire, CST816_SLAVE_ADDRESS, I2C_SDA, I2C_SCL)) {
        touch.disableAutoSleep();
    }

    // 2. 初始化背板 IMU I2C (優先掃描 Wire1: 5/6，若無則掃描 Wire: 21/22)
    Wire1.begin(IMU_SDA, IMU_SCL);
    if (qmi.begin(Wire1, QMI8658_L_SLAVE_ADDRESS, IMU_SDA, IMU_SCL) ||
        qmi.begin(Wire1, QMI8658_H_SLAVE_ADDRESS, IMU_SDA, IMU_SCL) ||
        qmi.begin(Wire, QMI8658_L_SLAVE_ADDRESS, I2C_SDA, I2C_SCL) ||
        qmi.begin(Wire, QMI8658_H_SLAVE_ADDRESS, I2C_SDA, I2C_SCL)) {
        qmi.configGyroscope(SensorQMI8658::GYR_RANGE_512DPS, SensorQMI8658::GYR_ODR_112_1Hz);
        qmi.enableGyroscope();
        hasQMI = true;
    }

    // 3. 初始化彩色螢幕 (正確 SPI 腳位: MOSI 18, SCLK 19, CS 14, DC 15)
    gfx->begin();
    gfx->fillScreen(BLACK);
    drawUI("READY", CYAN);

    BLEDevice::init("T-QT-C6 Remote");
    BLEServer* pServer = BLEDevice::createServer();
    pServer->setCallbacks(new MyServerCallbacks());

    hid = new BLEHIDDevice(pServer);
    inputKeyboard = hid->inputReport(1);
    inputMouse    = hid->inputReport(2);

    hid->manufacturer()->setValue("LilyGO");
    hid->pnp(0x02, 0xe502, 0xa111, 0x0210);
    hid->hidInfo(0x00, 0x01);

    BLESecurity* pSecurity = new BLESecurity();
    pSecurity->setAuthenticationMode(ESP_LE_AUTH_BOND);

    hid->reportMap((uint8_t*)hidReportDescriptor, sizeof(hidReportDescriptor));
    hid->startServices();

    BLEAdvertising* pAdvertising = pServer->getAdvertising();
    pAdvertising->setAppearance(HID_KEYBOARD);
    pAdvertising->addServiceUUID(hid->hidService()->getUUID());
    pAdvertising->start();
    hid->setBatteryLevel(100);
}

void loop() {
    unsigned long now = millis();

    if (deviceConnected != lastConnState) {
        lastConnState = deviceConnected;
        drawUI(deviceConnected ? "READY" : "OFFLINE", deviceConnected ? GREEN : RED);
    }

    if (screenOn && (now - lastActivityTime > SCREEN_TIMEOUT)) {
        digitalWrite(TFT_BL, LOW);
        screenOn = false;
    }

    int16_t tx[2], ty[2];
    uint8_t touched = touch.getPoint(tx, ty, 2);

    if (touched > 0 && !isTouching) {
        wakeScreen();
        isTouching = true;
        startX = lastX = tx[0];
        startY = lastY = ty[0];
        touchStartTime = now;
        actionTriggered = false;
        isScrolling = false;
        activeDirKey = 0;
    }
    else if (touched > 0 && isTouching) {
        int16_t stepY = ty[0] - lastY;
        lastX = tx[0];
        lastY = ty[0];
        int16_t diffX = lastX - startX;
        int16_t diffY = lastY - startY;

        if (!pointerMode) {
            if (!actionTriggered && (abs(diffX) > SWIPE_THRESHOLD || abs(diffY) > SWIPE_THRESHOLD)) {
                if (abs(diffX) > abs(diffY)) {
                    activeDirKey = (diffX > 0) ? 0x4F : 0x50;
                    activeDirLabel = (diffX > 0) ? "RIGHT >" : "< LEFT";
                } else {
                    activeDirKey = (diffY > 0) ? 0x51 : 0x52;
                    activeDirLabel = (diffY > 0) ? "DOWN v" : "UP ^";
                }
                sendKey(activeDirKey, activeDirLabel, CYAN);
                actionTriggered = true;
                lastRepeatTime = now + 250;
            }
            else if (actionTriggered && activeDirKey != 0 && (now - lastRepeatTime > 140)) {
                sendKey(activeDirKey, activeDirLabel, CYAN);
                lastRepeatTime = now;
            }
            else if (!actionTriggered && (now - touchStartTime > 450)) {
                if (abs(diffX) < 12 && abs(diffY) < 12) {
                    sendKey(0x29, "BACK", YELLOW);
                    actionTriggered = true;
                }
            }
        } else {
            if (!isScrolling && abs(diffY) > 18 && abs(diffY) > abs(diffX) * 1.5) {
                isScrolling = true;
                actionTriggered = true;
                drawUI(diffY > 0 ? "SCROLL v" : "SCROLL ^", ORANGE);
            }

            if (isScrolling) {
                if (abs(stepY) >= 4) {
                    int8_t wheelStep = (stepY > 0) ? -2 : 2;
                    sendMouseReport(0, 0, 0, wheelStep);
                    lastActivityTime = now;
                }
            }
            else if (!actionTriggered && (now - touchStartTime > 450) && abs(diffX) < 12 && abs(diffY) < 12) {
                sendKey(0x29, "BACK", YELLOW);
                actionTriggered = true;
            }
            else if (now - touchStartTime > 60) {
                IMUdata gyr;
                if (hasQMI && qmi.getGyroscope(gyr.x, gyr.y, gyr.z)) {
                    float dx = -gyr.z * GYRO_SENSITIVITY;
                    float dy = -gyr.x * GYRO_SENSITIVITY;
                    if (abs(dx) > 1.0 || abs(dy) > 1.0) {
                        sendMouseReport(0, (int8_t)dx, (int8_t)dy, 0);
                        actionTriggered = true;
                        lastActivityTime = now;
                    }
                }
            }
        }
    }
    else if (touched == 0 && isTouching) {
        isTouching = false;
        if (!actionTriggered && (now - touchStartTime < 300)) {
            if (now - lastTapTime < 320) {
pointerMode = !pointerMode;
drawUI(pointerMode ? "AIR MOUSE" : "D-PAD", pointerMode ? ORANGE : CYAN);
lastTapTime = 0;
} else {
if (pointerMode) {
sendMouseClick();
} else {
sendKey(0x28, "OK", GREEN);
}
lastTapTime = now;
}
}
}
delay(8);
}
