#include <Arduino.h>
#include <Wire.h>
#include <BLEDevice.h>
#include <BLEUtils.h>
#include <BLEServer.h>
#include "BLE2902.h"
#include "BLEHIDDevice.h"
#include "HIDTypes.h"

// LILYGO T-QT-C6 官方腳位
#define I2C_SDA     21
#define I2C_SCL     22
#define TOUCH_INT   7
#define TOUCH_RST   23
#define TFT_BL      2
#define CST816_ADDR 0x15

BLEHIDDevice* hid;
BLECharacteristic* inputKeyboard;
bool deviceConnected = false;

// 標準 HID 鍵盤描述符 (無 Report ID，Android TV 100% 兼容)
const uint8_t hidReportDescriptor[] = {
    0x05, 0x01, 0x09, 0x06, 0xA1, 0x01,
    0x05, 0x07, 0x19, 0xE0, 0x29, 0xE7, 0x15, 0x00, 0x25, 0x01,
    0x75, 0x01, 0x95, 0x08, 0x81, 0x02,
    0x95, 0x01, 0x75, 0x08, 0x81, 0x01,
    0x95, 0x06, 0x75, 0x08, 0x15, 0x00, 0x25, 0x65,
    0x05, 0x07, 0x19, 0x00, 0x29, 0x65, 0x81, 0x00,
    0xC0
};

class MyServerCallbacks : public BLEServerCallbacks {
    void onConnect(BLEServer* pServer) { deviceConnected = true; }
    void onDisconnect(BLEServer* pServer) {
        deviceConnected = false;
        pServer->getAdvertising()->start();
    }
};

void sendKey(uint8_t keycode) {
    if (!deviceConnected) return;
    uint8_t report[8] = {0, 0, keycode, 0, 0, 0, 0, 0};
    inputKeyboard->setValue(report, sizeof(report));
    inputKeyboard->notify();
    delay(30);
    uint8_t empty[8] = {0};
    inputKeyboard->setValue(empty, sizeof(empty));
    inputKeyboard->notify();
}

// 強制輪詢讀取 CST816T (不依賴開機檢測，只要手指摸上去晶片就會自動醒來)
bool readTouch(int16_t &x, int16_t &y) {
    Wire.beginTransmission(CST816_ADDR);
    Wire.write(0x02);
    if (Wire.endTransmission(false) != 0) return false;

    if (Wire.requestFrom((uint8_t)CST816_ADDR, (uint8_t)5) < 5) return false;

    uint8_t fingers = Wire.read();
    uint8_t xh = Wire.read();
    uint8_t xl = Wire.read();
    uint8_t yh = Wire.read();
    uint8_t yl = Wire.read();

    if ((fingers & 0x0F) == 0) return false;
    x = ((xh & 0x0F) << 8) | xl;
    y = ((yh & 0x0F) << 8) | yl;
    return true;
}

bool isTouching = false;
int16_t startX = 0, startY = 0, lastX = 0, lastY = 0;
unsigned long touchStartTime = 0;
bool actionTriggered = false;
const int SWIPE_THRESHOLD = 18;

void setup() {
    Serial.begin(115200);

    // 關閉背光省電 (嘗試設為 HIGH 熄滅反相背光)
    pinMode(TFT_BL, OUTPUT);
    digitalWrite(TFT_BL, HIGH);

    // 喚醒 CST816T 觸控晶片
    pinMode(TOUCH_INT, INPUT_PULLUP);
    pinMode(TOUCH_RST, OUTPUT);
    digitalWrite(TOUCH_RST, LOW);
    delay(20);
    digitalWrite(TOUCH_RST, HIGH);
    delay(100);

    Wire.begin(I2C_SDA, I2C_SCL);
    Wire.setClock(100000); // 使用標準 100kHz I2C 確保穩定通訊

    // 關閉 CST816T 自動休眠 (寫入 0xFE 暫存器 = 1)，讓它隨時保持清醒回應！
    Wire.beginTransmission(CST816_ADDR);
    Wire.write(0xFE);
    Wire.write(0x01);
    Wire.endTransmission();

    BLEDevice::init("T-QT-C6 Remote");
    BLEServer* pServer = BLEDevice::createServer();
    pServer->setCallbacks(new MyServerCallbacks());

    hid = new BLEHIDDevice(pServer);
    inputKeyboard = hid->inputReport(0);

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
    if (!deviceConnected) {
        delay(100);
        return;
    }

    int16_t tx = 0, ty = 0;
    bool touched = readTouch(tx, ty);
    unsigned long now = millis();

    if (touched && !isTouching) {
        isTouching = true;
        startX = lastX = tx;
        startY = lastY = ty;
        touchStartTime = now;
        actionTriggered = false;
    } else if (touched && isTouching) {
        lastX = tx;
        lastY = ty;
        // 長按約半秒 -> 返回鍵 (ESC)
        if (!actionTriggered && (now - touchStartTime > 500)) {
            if (abs(lastX - startX) < 15 && abs(lastY - startY) < 15) {
                sendKey(0x29); // KEY_ESC
                actionTriggered = true;
            }
        }
    } else if (!touched && isTouching) {
        isTouching = false;
        int16_t diffX = lastX - startX;
        int16_t diffY = lastY - startY;
        unsigned long duration = now - touchStartTime;

        if (!actionTriggered) {
            if (abs(diffX) > SWIPE_THRESHOLD || abs(diffY) > SWIPE_THRESHOLD) {
                if (abs(diffX) > abs(diffY)) {
                    sendKey(diffX > 0 ? 0x4F : 0x50); // 右 / 左
                } else {
                    sendKey(diffY > 0 ? 0x51 : 0x52); // 下 / 上
                }
            } else if (duration < 300) {
                sendKey(0x28); // 單擊 -> 確定 (Enter)
            }
        }
    }
    delay(15);
}
