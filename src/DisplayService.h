#ifndef DISPLAYSERVICE_H
#define DISPLAYSERVICE_H

#include <Arduino.h>
#include <Adafruit_GFX.h>
#include <Adafruit_ST7789.h>
#include <Fonts/FreeSansBold24pt7b.h>
#include <Fonts/FreeSansBold9pt7b.h>
#include <SPI.h>

#include "TaskService.h"
#include "DataPacket.h"
#include "WifiService.h"
#include "TimeService.h"
#include "MedService.h"
#include "BatteryService.h"

#include "DisplayAssets.h"

// Periodic refresh so a screen disturbed by a glitch recovers by itself
#define DISPLAY_REDRAW_INTERVAL_MS 600000UL   // full redraw: 10 minutes
#define DISPLAY_REINIT_INTERVAL_MS 3600000UL  // controller re-init: 60 minutes

class DisplayService : public TaskService {
public:
    DisplayService(SPIClass* spiInstance, Adafruit_ST7789* tftDisplay, int8_t sckPin, int8_t misoPin, int8_t mosiPin, int8_t csPin)
        : spiInstance_(spiInstance), tftDisplay_(tftDisplay), sckPin_(sckPin), misoPin_(misoPin), mosiPin_(mosiPin), csPin_(csPin) {}

    void setDisplaySize(uint16_t displayWidth, uint16_t displayHeight, uint8_t displayRotation) {
        displayWidth_    = displayWidth;
        displayHeight_   = displayHeight;
        displayRotation_ = displayRotation;
    }

    void setSupportingService(WifiService* wifiInstance, TimeService* timeInstance, BatteryService* batteryInstance, MedService* medInstance) {
        wifiInstance_    = wifiInstance;
        timeInstance_    = timeInstance;
        batteryInstance_ = batteryInstance;
        medInstance_     = medInstance;
    }

    void initiateDisplay() {
        spiInstance_ -> begin(sckPin_, misoPin_, mosiPin_, csPin_);
        tftDisplay_  -> init(displayWidth_, displayHeight_);
        tftDisplay_  -> setRotation(displayRotation_);
        lastInitMs_ = millis();
    }

    void setBaseLayout() {
        tftDisplay_ -> fillScreen(0x0821);                     // Background layer

        // The screen is blank now: forget what was drawn so everything is drawn again
        lastBatteryLevel_ = 255;
        lastHour_ = 255;
        lastMinute_ = 255;
        lastRedrawMs_ = millis();

        tftDisplay_ -> drawCircle(16, 24, 8, ST77XX_WHITE);    // WiFi indicator border
        tftDisplay_ -> drawCircle(16, 24, 7, ST77XX_WHITE);    // WiFi indicator border

        //tftDisplay_ -> drawRoundRect(8, 43, 16, 99, 2, ST77XX_WHITE);
        tftDisplay_ -> drawRoundRect(8, 43, 16, 99, 4, ST77XX_WHITE);   // Battery indicator border
        tftDisplay_ -> drawRoundRect(9, 44, 14, 97, 2, ST77XX_WHITE);   // Battery indicator border
        
        tftDisplay_ -> fillRoundRect(40, 168, 160, 96, 16, 0x2925);     // Medicine info box

        tftDisplay_ -> drawRGBBitmap(215,  32, upper_button_img,  18, 50);
        tftDisplay_ -> drawRGBBitmap(215, 188, lower_button_img,  18, 50);
        tftDisplay_ -> drawRGBBitmap(  7, 160, power_switch_img,  18, 98);
        tftDisplay_ -> drawRGBBitmap( 56,  21, device_title_img, 128, 24);
    }

    void setWifiIndicator(bool statusConnection) {
        if(statusConnection)  tftDisplay_ -> fillCircle(16, 24, 4, 0x67E0);  // Wifi indicator (Green)
        if(!statusConnection) tftDisplay_ -> fillCircle(16, 24, 4, 0xF800);  // Wifi indicator (Red)
    }

    void setWifiIndicator() {
        if(!wifiInstance_) return;
        bool wifiConnection = wifiInstance_ -> isConnected();
        setWifiIndicator(wifiConnection);
    }

    void setBatteryIndicator(uint8_t percentage) {
        uint8_t newLevel = 0;

        if (percentage >= 95)      newLevel = 5;
        else if (percentage >= 75) newLevel = 4;
        else if (percentage >= 50) newLevel = 3;
        else if (percentage >= 25) newLevel = 2;
        else if (percentage >= 5)  newLevel = 1;
        else newLevel = 0;

        if (newLevel == lastBatteryLevel_) return;
        lastBatteryLevel_ = newLevel;

        tftDisplay_ -> fillRect(11, 122, 10, 17, 0x0821); // Bar 1
        tftDisplay_ -> fillRect(11, 103, 10, 17, 0x0821); // Bar 2
        tftDisplay_ -> fillRect(11,  84, 10, 17, 0x0821); // Bar 3
        tftDisplay_ -> fillRect(11,  65, 10, 17, 0x0821); // Bar 4
        tftDisplay_ -> fillRect(11,  46, 10, 17, 0x0821); // Bar 5

        if (newLevel >= 1) tftDisplay_ -> fillRect(11, 122, 10, 17, 0x3CE8); // Bar 1
        if (newLevel >= 2) tftDisplay_ -> fillRect(11, 103, 10, 17, 0x3CE8); // Bar 2
        if (newLevel >= 3) tftDisplay_ -> fillRect(11,  84, 10, 17, 0x3CE8); // Bar 3
        if (newLevel >= 4) tftDisplay_ -> fillRect(11,  65, 10, 17, 0x3CE8); // Bar 4
        if (newLevel >= 5) tftDisplay_ -> fillRect(11,  46, 10, 17, 0x3CE8); // Bar 5
    }

    void setBatteryIndicator() {
        if(!batteryInstance_) return;
        uint8_t batteryPercentage = batteryInstance_ -> getBatteryPercentage();
        setBatteryIndicator(batteryPercentage);
    }

    void setTimeDisplay(uint8_t hourDisplay, uint8_t minuteDisplay) {
        char buffer[3];

        if (hourDisplay >= 24)   hourDisplay   = 0;
        if (minuteDisplay >= 60) minuteDisplay = 0;

        tftDisplay_->setFont(&FreeSansBold24pt7b);
        tftDisplay_->setTextWrap(false);
        tftDisplay_->setTextColor(ST77XX_WHITE);

        bool needRedraw = false;

        if (hourDisplay != lastHour_) {
            tftDisplay_->fillRect(60, 68, 52, 37, 0x0821);
            sprintf(buffer, "%02u", hourDisplay);
            tftDisplay_->setCursor(59, 102);
            tftDisplay_->print(buffer);
            lastHour_ = hourDisplay;
            needRedraw = true;
        }

        if (minuteDisplay != lastMinute_) {
            tftDisplay_->fillRect(133, 68, 52, 37, 0x0821);
            sprintf(buffer, "%02u", minuteDisplay);
            tftDisplay_->setCursor(132, 102);
            tftDisplay_->print(buffer);
            lastMinute_ = minuteDisplay;
            needRedraw = true;
        }

        if (needRedraw) {
            tftDisplay_->fillRect(113, 68, 19, 37, 0x0821);
            tftDisplay_->setCursor(117, 98);
            tftDisplay_->print(":");
        }
    }

    void setTimeDisplay() {
        if(!timeInstance_) return;
        uint8_t hourTime = timeInstance_ -> getTimeHour();
        uint8_t minuteTime = timeInstance_ -> getTimeMin();
        setTimeDisplay(hourTime, minuteTime);
    }

    void setMedicineName(const char* medName) {
        tftDisplay_ -> setFont(&FreeSansBold9pt7b);
        tftDisplay_ -> setTextWrap(false);
        tftDisplay_ -> setTextColor(ST77XX_WHITE);

        char buffer[MAX_DISP_MED_NAME_LENGTH + 1];
        size_t len = strlen(medName);

        if (len > MAX_DISP_MED_NAME_LENGTH) {
            strncpy(buffer, medName, MAX_DISP_MED_NAME_LENGTH);
            buffer[MAX_DISP_MED_NAME_LENGTH] = '\0';

            buffer[MAX_DISP_MED_NAME_LENGTH - 1] = '.';
            buffer[MAX_DISP_MED_NAME_LENGTH - 2] = '.';
        } else {
            sprintf(buffer, "%s", medName);
        }

        int16_t x1, y1;
        uint16_t w1, h1;
        tftDisplay_ -> fillRect(39, 126, 166, 28, 0x0821);
        tftDisplay_ -> getTextBounds(String(buffer), 122, 140, &x1, &y1, &w1, &h1);
        tftDisplay_ -> setCursor(122 - 2 - round(w1/2), 140 - 2 + round(h1/2));
        tftDisplay_ -> print(buffer);
    }

    void clearMedicineName() {
        tftDisplay_ -> fillRect(39, 126, 166, 28, 0x0821);
    }

    // Short boot progress text (max 18 chars) in the medicine name area.
    // The first normal update replaces it.
    void setBootStatus(const char* status) {
        setMedicineName(status);
    }

    // Draws all dynamic parts now instead of waiting for the next interval.
    void forceUpdate() {
        lastUpdate = millis();
        onUpdate();
    }

    void setMedicineDesc(float medDosage, const char* medUnit) {
        int16_t x1, y1;
        uint16_t w1, h1;
        tftDisplay_ -> fillRect(45, 190, 150, 26, 0x2925);
        tftDisplay_ -> getTextBounds(String(int(medDosage)), 120, 203, &x1, &y1, &w1, &h1);
        tftDisplay_ -> setCursor(120 - 2 - round(w1/2), 203 - 2 + round(h1/2));
        tftDisplay_ -> print(String(int(medDosage)));

        tftDisplay_ -> fillRect(45, 216, 150, 26, 0x2925);
        tftDisplay_ -> getTextBounds(String(medUnit), 120, 229, &x1, &y1, &w1, &h1);
        tftDisplay_ -> setCursor(120 - 2 - round(w1/2), 229 - 2 + round(h1/2));
        tftDisplay_ -> print(String(medUnit));
    }

    void setGenericDesc(const char* textDesc1, const char* textDesc2) {
        int16_t x1, y1;
        uint16_t w1, h1;

        tftDisplay_ -> fillRect(45, 190, 150, 26, 0x2925);
        tftDisplay_ -> getTextBounds(String(textDesc1), 120, 203, &x1, &y1, &w1, &h1);
        tftDisplay_ -> setCursor(120 - 2 - round(w1/2), 203 - 2 + round(h1/2));
        tftDisplay_ -> print(String(textDesc1));

        tftDisplay_ -> fillRect(45, 216, 150, 26, 0x2925);
        tftDisplay_ -> getTextBounds(String(textDesc2), 120, 229, &x1, &y1, &w1, &h1);
        tftDisplay_ -> setCursor(120 - 2 - round(w1/2), 229 - 2 + round(h1/2));
        tftDisplay_ -> print(String(textDesc2));
    }

    void clearMedicineDesc() {
        tftDisplay_ -> fillRect(45, 190, 150, 26, 0x2925);
        tftDisplay_ -> fillRect(45, 216, 150, 26, 0x2925);
    }

    void setMedicineDisplay() {
        if(!medInstance_) return;

        if(!(medInstance_ -> hasDueMedicines()) && noNotificationActive) {
            noMedicineDisplayed = true;

            clearMedicineName();
            clearMedicineDesc();
            setMedicineName("-No Medicine Due-");
        }

        DueMedicineList due[MAX_MEDICINES];
        size_t count = 0;

        if (medInstance_ -> getDueMedicines(due, count) && count > 0) {
            noMedicineDisplayed = false;

            setMedicineName(due -> name);
            setMedicineDesc(due -> dosage, due -> unit);
        }
    }

    void setNotificationDisplay() {
        if(!noMedicineDisplayed) return;
        noNotificationActive = false;

        clearMedicineName();
        clearMedicineDesc();

        setMedicineName("Device Alarm!");
        setGenericDesc("Click upper", "button to confirm");
    }

    void clearNotificationDisplay() {
        noNotificationActive = true;

        clearMedicineName();
        clearMedicineDesc();
    }

protected:
    void onStart() override {
        initiateDisplay();
        setBaseLayout();
        clearMedicineName();
        clearMedicineDesc();
    }

    void onUpdate() override {
        refreshScreenIfIdle();

        setWifiIndicator();
        setBatteryIndicator();
        setTimeDisplay();
        setMedicineDisplay();
    }

private:
    // Never while an alarm or notification is on the screen.
    void refreshScreenIfIdle() {
        bool busy = !noNotificationActive || (medInstance_ && medInstance_->hasDueMedicines());
        if (busy) return;

        if (millis() - lastInitMs_ >= DISPLAY_REINIT_INTERVAL_MS) {
            initiateDisplay();
            setBaseLayout();
        } else if (millis() - lastRedrawMs_ >= DISPLAY_REDRAW_INTERVAL_MS) {
            setBaseLayout();
        }
    }

    uint8_t lastBatteryLevel_ = 255;
    uint8_t lastHour_ = 255;
    uint8_t lastMinute_ = 255;
    uint32_t lastInitMs_ = 0;
    uint32_t lastRedrawMs_ = 0;

    SPIClass* spiInstance_ = nullptr ;
    Adafruit_ST7789* tftDisplay_ = nullptr;

    WifiService* wifiInstance_ = nullptr;
    TimeService* timeInstance_ = nullptr;
    MedService* medInstance_ = nullptr;
    BatteryService* batteryInstance_ = nullptr;

    bool noMedicineDisplayed = true;
    bool noNotificationActive = true;

    int8_t sckPin_;
    int8_t misoPin_;
    int8_t mosiPin_;
    int8_t csPin_;

    uint16_t displayWidth_;
    uint16_t displayHeight_;
    uint8_t displayRotation_;
};

#endif