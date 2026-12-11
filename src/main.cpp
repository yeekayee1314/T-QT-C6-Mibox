#include <Arduino.h>
#include <Wire.h>
#include <BLEDevice.h>
#include <BLEUtils.h>
#include <BLEServer.h>
#include "BLE2902.h"
#include "BLEHIDDevice.h"
#include "HIDTypes.h"
#include "TouchDrvCSTXXX.hpp"

// H714-01 官方標準腳位定義
#define I2C_SDA     21
#define I2C_SCL     22
#define TOUCH_INT   7
#define TOUCH_RST   23
#define TFT_BL      2
#define PWR_EN      3   // 背板外設供電控制

TouchDrvCSTXXX touch;
BLEHIDDevice* hid;
BLECharacteristic* inputKeyboard;
bool deviceConnected = false;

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
    void onConnect(BLEServer* pServer) {
        deviceConnected = true;
        // 連上藍牙時背光閃 2 下提示 (HIGH=亮, LOW=滅)
        for (int i = 0; i < 2; i++) {
            digitalWrite(TFT_BL, HIGH); delay(120);
            digitalWrite(TFT_BL, LOW);  delay(120);
        }
    }
    void onDisconnect(BLEServer* pServer) {
        deviceConnected = false;
        pServer->getAdvertising()->start();
    }
};

void sendKey(uint8_t keycode) {
    if (!deviceConnected) return;
    digitalWrite(TFT_BL, HIGH); // 每次操作閃一下背光
    uint8_t report[8] = {0, 0, keycode, 0, 0, 0, 0, 0};
    inputKeyboard->setValue(report, sizeof(report));
    inputKeyboard->notify();
    delay(30);
    uint8_t empty[8] = {0};
    inputKeyboard->setValue(empty, sizeof(empty));
    inputKeyboard->notify();
    digitalWrite(TFT_BL, LOW);
}

bool isTouching = false;
int16_t startX = 0, startY = 0, lastX = 0, lastY = 0;
unsigned long touchStartTime = 0;
bool actionTriggered = false;
const int SWIPE_THRESHOLD = 18;

void setup() {
    Serial.begin(115200);

    // 開啟背板供電及背光腳位
    pinMode(PWR_EN, OUTPUT);
    digitalWrite(PWR_EN, HIGH);
    pinMode(TFT_BL, OUTPUT);
    digitalWrite(TFT_BL, HIGH); // 開機亮起背光 0.4 秒確認供電正常
    delay(400);
    digitalWrite(TFT_BL, LOW);

    Wire.begin(I2C_SDA, I2C_SCL);

    // 使用官方 SensorLib 庫初始化 CST816T 觸控
    touch.setPins(TOUCH_RST, TOUCH_INT);
    if (touch.begin(Wire, CST816_SLAVE_ADDRESS, I2C_SDA, I2C_SCL)) {
        touch.disableAutoSleep(); // 關閉觸控自動休眠
        // 觸控初始化成功 -> 背光快閃 3 下確認！
        for (int i = 0; i < 3; i++) {
            digitalWrite(TFT_BL, HIGH); delay(80);
            digitalWrite(TFT_BL, LOW);  delay(80);
        }
    }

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

    int16_t tx[2], ty[2];
    uint8_t touched = touch.getPoint(tx, ty, 2);
    unsigned long now = millis();

    if (touched > 0 && !isTouching) {
        isTouching = true;
        startX = lastX = tx[0];
        startY = lastY = ty[0];
        touchStartTime = now;
        actionTriggered = false;
    } else if (touched > 0 && isTouching) {
        lastX = tx[0];
        lastY = ty[0];
        if (!actionTriggered && (now - touchStartTime > 500)) {
            if (abs(lastX - startX) < 15 && abs(lastY - startY) < 15) {
                sendKey(0x29); // 長按 -> 返回鍵 (ESC)
                actionTriggered = true;
            }
        }
    } else if (touched == 0 && isTouching) {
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
