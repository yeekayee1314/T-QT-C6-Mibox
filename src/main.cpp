#include <Arduino.h>
#include <Wire.h>
#include <BleKeyboard.h>
#include "TouchDrvCSTXXX.hpp"

#define I2C_SDA 21
#define I2C_SCL 22
#define TOUCH_INT 20
#define TOUCH_RST 19

BleKeyboard bleKeyboard("T-QT-C6 MiBox", "LilyGO", 100);
TouchDrvCSTXXX touch;

bool isTouching = false;
int16_t startX = 0, startY = 0;
int16_t lastX = 0, lastY = 0;
unsigned long touchStartTime = 0;
unsigned long lastTapTime = 0;
bool actionTriggered = false;

const int SWIPE_THRESHOLD = 25;

void setup() {
    Serial.begin(115200);
    Wire.begin(I2C_SDA, I2C_SCL);

    touch.setPins(TOUCH_RST, TOUCH_INT);
    touch.begin(Wire, CST816_SLAVE_ADDRESS, I2C_SDA, I2C_SCL);

    bleKeyboard.begin();
}

void loop() {
    if (!bleKeyboard.isConnected()) {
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
    }
    else if (touched > 0 && isTouching) {
        lastX = tx[0];
        lastY = ty[0];

        // 長按約半秒 -> 返回鍵
        if (!actionTriggered && (now - touchStartTime > 550)) {
            if (abs(lastX - startX) < 15 && abs(lastY - startY) < 15) {
                bleKeyboard.write(KEY_ESC);
                actionTriggered = true;
            }
        }
    }
    else if (touched == 0 && isTouching) {
        isTouching = false;
        int16_t diffX = lastX - startX;
        int16_t diffY = lastY - startY;
        unsigned long duration = now - touchStartTime;

        if (!actionTriggered) {
            // 上下左右滑動 -> 方向鍵
            if (abs(diffX) > SWIPE_THRESHOLD || abs(diffY) > SWIPE_THRESHOLD) {
                if (abs(diffX) > abs(diffY)) {
                    bleKeyboard.write(diffX > 0 ? KEY_RIGHT_ARROW : KEY_LEFT_ARROW);
                } else {
                    bleKeyboard.write(diffY > 0 ? KEY_DOWN_ARROW : KEY_UP_ARROW);
                }
            }
            // 短按點擊
            else if (duration < 300) {
                if (now - lastTapTime < 350) {
                    bleKeyboard.write(KEY_MEDIA_WWW_HOME); // 雙擊 -> 主頁
                    lastTapTime = 0;
                } else {
                    bleKeyboard.write(KEY_RETURN);         // 單擊 -> 確定
                    lastTapTime = now;
                }
            }
        }
    }
    delay(10);
}
