#ifndef BATTERYSERVICE_H
#define BATTERYSERVICE_H

#include <Arduino.h>
#include "TaskService.h"

#define ADC_MEASUREMENT_FILTER_SIZE 100

/**
 * \brief Service for monitoring battery voltage using ADC with moving average and deadband filtering.
 *
 * Features:
 *  - Moving average filter over fixed buffer size.
 *  - Deadband filter to avoid frequent small percentage updates.
 *  - Support for voltage divider scaling.
 *  - Reports battery percentage based on configured min/max voltages.
 */
class BatteryService : public TaskService {
public:
    /**
     * \brief Construct a BatteryService.
     * \param batteryAdcPin       ADC pin used to read battery voltage.
     * \param minimumMillivolts   Minimum battery voltage in millivolts (0%).
     * \param maximumMillivolts   Maximum battery voltage in millivolts (100%).
     */
    BatteryService(uint8_t batteryAdcPin, uint32_t minimumMillivolts, uint32_t maximumMillivolts)
        : batteryAdcPin_(batteryAdcPin), minimumMillivolts_(minimumMillivolts), maximumMillivolts_(maximumMillivolts) {}

    /**
     * \brief Set deadband threshold in percent points.
     *        If change < deadband, percentage is not updated.
     */
    bool setDeadbandMeasurement(uint8_t percentage) {
        deadbandMeasurement_ = (percentage >= 100.0f) ? 100.0f : static_cast<float>(percentage);
        return true;
    }

    /**
     * \brief Set voltage divider ratio (e.g., 2.0 for 1:2 divider).
     */
    void setVoltageDividerRatio(float ratio) {
        voltageDividerRatio_ = (ratio <= 0.0f) ? 1.0f : ratio;
    }

    /**
     * \brief Get last reported battery percentage (0–100).
     */
    float getBatteryPercentage() const {
        return (batteryPercentage_ >= 100.0f) ? 100.0f : batteryPercentage_;
    }

protected:
    void onStart() override {
        pinMode(batteryAdcPin_, INPUT);
        analogReadResolution(12);

        readingSize_   = 0;
        bufferCount_   = 0;
        bufferSum_     = 0;
        batteryPercentage_ = 0;
        lastReportedPercentage_ = 0;
    }

    void onUpdate() override {
        // Read ADC in millivolts from the correct pin
        rawAnalogMiliVolts_ = analogReadMilliVolts(batteryAdcPin_);

        // Remove old value if buffer already full
        bufferSum_ -= adcReading_[readingSize_];
        // Store new value
        adcReading_[readingSize_] = rawAnalogMiliVolts_;
        bufferSum_ += rawAnalogMiliVolts_;

        // Advance circular buffer index
        readingSize_ = (readingSize_ + 1) % ADC_MEASUREMENT_FILTER_SIZE;

        // Track number of valid entries
        if (bufferCount_ < ADC_MEASUREMENT_FILTER_SIZE) {
            bufferCount_++;
        }

        // Compute moving average
        float avgMilliVolts = static_cast<float>(bufferSum_) / bufferCount_;

        // Scale up according to divider ratio (restore actual battery voltage in millivolts)
        float realMilliVolts = avgMilliVolts * voltageDividerRatio_;

        // Convert to percentage
        float newPercentage = ((realMilliVolts - minimumMillivolts_) * 100.0f) / (maximumMillivolts_ - minimumMillivolts_);
        if (newPercentage < 0) newPercentage = 0;
        if (newPercentage > 100.0f) newPercentage = 100.0f;

        // Apply deadband: only update if difference is larger than threshold
        float delta = fabs(newPercentage - lastReportedPercentage_);
        if (delta >= deadbandMeasurement_) {
            batteryPercentage_ = newPercentage;
            lastReportedPercentage_ = newPercentage;
        }
    }

private:
    uint16_t adcReading_[ADC_MEASUREMENT_FILTER_SIZE];
    uint32_t bufferSum_ = 0;
    size_t   bufferCount_ = 0;
    size_t   readingSize_ = 0;

    uint16_t rawAnalogMiliVolts_ = 0;

    uint8_t  batteryAdcPin_;
    uint32_t minimumMillivolts_;   ///< Voltage at 0% in millivolts
    uint32_t maximumMillivolts_;   ///< Voltage at 100% in millivolts

    float    batteryPercentage_ = 0;
    float    lastReportedPercentage_ = 0;
    float    deadbandMeasurement_ = 0; ///< Percent points
    float    voltageDividerRatio_ = 1.0f; ///< e.g., 2.0 for 1:2 divider
};

#endif
