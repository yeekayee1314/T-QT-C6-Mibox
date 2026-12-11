#include <Arduino.h>
#include <Wire.h>
#include <BLEDevice.h>
#include <BLEUtils.h>
#include <BLEServer.h>
#include "BLE2902.h"
#include "BLEHIDDevice.h"
#include "HIDTypes.h"
#include "TouchDrvCSTXXX.hpp"

// LILYGO T-QT-C6 官方正確腳位
#define I2C_SDA   21
#define I2C_SCL   22
#define TOUCH_INT 7
#define TOUCH_RST 23
#define TFT_BL    2

TouchDrvCSTXXX touch;
BLEHIDDevice* hid;
BLECharacteristic* inputKeyboard;
BLECharacteristic* inputMedia;
bool deviceConnected = false;

const uint8_t hidReportDescriptor[] = {
    0x05, 0x01, 0x09, 0x06, 0xA1, 0x01, 0x85, 0x01,
    0x05, 0x07, 0x19, 0xE0, 0x29, 0xE7, 0x15, 0x00, 0x25, 0x01,
    0x75, 0x01, 0x95, 0x08, 0x81, 0x02, 0x95, 0x01, 0x75, 0x08, 0x81, 0x01,
    0x95, 0x06, 0x75, 0x08, 0x15, 0x00, 0x25, 0x65, 0x05, 0x07,
    0x19, 0x00, 0x29, 0x65, 0x81, 0x00, 0xC0,
    0x05, 0x0C, 0x09, 0x01, 0xA1, 0x01, 0x85, 0x02,
    0x15, 0x00, 0x25, 0x01, 0x75, 0x01, 0x95, 0x08,
    0x0A, 0x23, 0x02, // AC Home
    0x0A, 0x24, 0x02, // AC Back
    0x09, 0xCD,       // Play/Pause
    0x09, 0xE9,       // Vol+
    0x09, 0xEA,       // Vol-
    0x09, 0xE2,       // Mute
    0x09, 0x00, 0x09, 0x00,
    0x81, 0x02, 0xC0
};

class MyServerCallbacks : public BLEServerCallbacks {
    void onConnect(BLEServer* pServer) {
        deviceConnected = true;
        // 連上藍牙時背光閃兩下提示
        for (int i = 0; i < 2; i++) {
            digitalWrite(TFT_BL, HIGH); delay(100);
            digitalWrite(TFT_BL, LOW);  delay(100);
        }
    }
    void onDisconnect(BLEServer* pServer) {
        deviceConnected = false;
        pServer->getAdvertising()->start();
    }
};

void sendKey(uint8_t keycode) {
    if (!deviceConnected) return;
    // 每次觸發按鍵，背光微閃 30ms 畀你手感確認
    digitalWrite(TFT_BL, HIGH);
    uint8_t report[8] = {0, 0, keycode, 0, 0, 0, 0, 0};
    inputKeyboard->setValue(report, sizeof(report));
    inputKeyboard->notify();
    delay(25);
    uint8_t empty[8] = {0};
    inputKeyboard->setValue(empty, sizeof(empty));
    inputKeyboard->notify();
    digitalWrite(TFT_BL, LOW);
}

void sendMedia(uint8_t mask) {
    if (!deviceConnected) return;
    digitalWrite(TFT_BL, HIGH);
    inputMedia->setValue(&mask, 1);
    inputMedia->notify();
    delay(25);
    uint8_t empty = 0;
    inputMedia->setValue(&empty, 1);
    inputMedia->notify();
    digitalWrite(TFT_BL, LOW);
}

bool isTouching = false;
int16_t startX = 0, startY = 0, lastX = 0, lastY = 0;
unsigned long touchStartTime = 0, lastTapTime = 0;
bool actionTriggered = false;
const int SWIPE_THRESHOLD = 20; // 稍微調高靈敏度，輕掃即觸發

void setup() {
    Serial.begin(115200);
    pinMode(TFT_BL, OUTPUT);
    digitalWrite(TFT_BL, HIGH); // 開機亮起背光表示啟動成功
    delay(300);
    digitalWrite(TFT_BL, LOW);

    Wire.begin(I2C_SDA, I2C_SCL);

    // 正確初始化 CST816T 觸控晶片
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
    if (!deviceConnected) {
        // 未連線時每隔 2 秒微閃一下提示待命
        digitalWrite(TFT_BL, HIGH); delay(30);
        digitalWrite(TFT_BL, LOW);  delay(1970);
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
        // 長按約半秒 -> 返回鍵
        if (!actionTriggered && (now - touchStartTime > 500)) {
            if (abs(lastX - startX) < 15 && abs(lastY - startY) < 15) {
                sendMedia(0x02); // AC Back
                sendKey(0x29);   // 同時補發 ESC 鍵，雙保險確保小米盒返回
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
                if (now - lastTapTime < 350) {
                    sendMedia(0x01); // 雙擊 -> 主頁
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
