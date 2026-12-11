#include <Arduino.h>
#include <Wire.h>
#include <BLEDevice.h>
#include <BLEUtils.h>
#include <BLEServer.h>
#include "BLE2902.h"
#include "BLEHIDDevice.h"
#include "HIDTypes.h"
#include "TouchDrvCSTXXX.hpp"

#define I2C_SDA 21
#define I2C_SCL 22
#define TOUCH_INT 20
#define TOUCH_RST 19

TouchDrvCSTXXX touch;
BLEHIDDevice* hid;
BLECharacteristic* inputKeyboard;
BLECharacteristic* inputMedia;
bool deviceConnected = false;

// 標準 HID 鍵盤 + 多媒體按鍵描述符
const uint8_t hidReportDescriptor[] = {
    // Report ID 1: 標準鍵盤
    0x05, 0x01, 0x09, 0x06, 0xA1, 0x01, 0x85, 0x01,
    0x05, 0x07, 0x19, 0xE0, 0x29, 0xE7, 0x15, 0x00, 0x25, 0x01,
    0x75, 0x01, 0x95, 0x08, 0x81, 0x02, 0x95, 0x01, 0x75, 0x08, 0x81, 0x01,
    0x95, 0x06, 0x75, 0x08, 0x15, 0x00, 0x25, 0x65, 0x05, 0x07,
    0x19, 0x00, 0x29, 0x65, 0x81, 0x00, 0xC0,
    // Report ID 2: 多媒體控制 (Home / 音量等)
    0x05, 0x0C, 0x09, 0x01, 0xA1, 0x01, 0x85, 0x02,
    0x15, 0x00, 0x25, 0x01, 0x75, 0x01, 0x95, 0x08,
    0x0A, 0x23, 0x02, // AC Home (主頁)
    0x0A, 0x24, 0x02, // AC Back (返回)
    0x09, 0xCD,       // Play/Pause
    0x09, 0xE9,       // Volume Up
    0x09, 0xEA,       // Volume Down
    0x09, 0xE2,       // Mute
    0x09, 0x00, 0x09, 0x00,
    0x81, 0x02, 0xC0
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
    delay(20);
    uint8_t empty[8] = {0};
    inputKeyboard->setValue(empty, sizeof(empty));
    inputKeyboard->notify();
}

void sendMedia(uint8_t mask) {
    if (!deviceConnected) return;
    inputMedia->setValue(&mask, 1);
    inputMedia->notify();
    delay(20);
    uint8_t empty = 0;
    inputMedia->setValue(&empty, 1);
    inputMedia->notify();
}

bool isTouching = false;
int16_t startX = 0, startY = 0, lastX = 0, lastY = 0;
unsigned long touchStartTime = 0, lastTapTime = 0;
bool actionTriggered = false;
const int SWIPE_THRESHOLD = 25;

void setup() {
    Serial.begin(115200);
    Wire.begin(I2C_SDA, I2C_SCL);

    touch.setPins(TOUCH_RST, TOUCH_INT);
    touch.begin(Wire, CST816_SLAVE_ADDRESS, I2C_SDA, I2C_SCL);

    BLEDevice::init("T-QT-C6 MiBox");
    BLEServer* pServer = BLEDevice::createServer();
    pServer->setCallbacks(new MyServerCallbacks());

    hid = new BLEHIDDevice(pServer);
    inputKeyboard = hid->inputReport(1);
    inputMedia = hid->inputReport(2);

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
    if (!deviceConnected) { delay(100); return; }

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
        // 長按約半秒 -> 返回鍵 (AC Back + ESC)
        if (!actionTriggered && (now - touchStartTime > 550)) {
            if (abs(lastX - startX) < 15 && abs(lastY - startY) < 15) {
                sendMedia(0x02); // Android TV 專用 AC Back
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
                    sendKey(diffX > 0 ? 0x4F : 0x50); // 0x4F=右, 0x50=左
                } else {
                    sendKey(diffY > 0 ? 0x51 : 0x52); // 0x51=下, 0x52=上
                }
            } else if (duration < 300) {
                if (now - lastTapTime < 350) {
                    sendMedia(0x01); // 雙擊 -> 主頁 (AC Home)
                    lastTapTime = 0;
                } else {
                    sendKey(0x28);   // 單擊 -> 確定 (Enter)
                    lastTapTime = now;
                }
            }
        }
    }
    delay(10);
}
