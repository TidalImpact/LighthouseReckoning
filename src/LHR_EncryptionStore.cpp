/**************************************************************************
 * Library:    Lighthouse Reckoning
 * File:       LHR_EncryptionStore.cpp
 * Author:     Fynn Jannis Schulz
 * Co-Design:  Jan Schulz
 * Version:    1.3.0
 * Platform:   ESP32 / RP2040 (Pico)
 * Description:
 *   Platform-specific persistent storage for the security nonce counter.
 *   Methods are members of LighthouseReckoning.
 *
 * License:    MIT
 **************************************************************************/

#include "LighthouseReckoning.h"


#if LHR_ENCRYPTION_SUPPORTED

// ================================================================
// ESP32 — Preferences / NVS
// ================================================================

#if defined(ESP32) || defined(ARDUINO_ARCH_ESP32)

#include <Preferences.h>

static Preferences prefs;
static const char* NVS_NAMESPACE = "lhr_sec";
static const char* NVS_KEY       = "nonce";


// Preferences::begin() fails when the namespace is already open, and
// enableEncryption(true) can be called repeatedly. Open it only once.
static bool prefsOpen = false;

bool LighthouseReckoning::_storageInit() {
    if (!prefsOpen) {
        prefsOpen = prefs.begin(NVS_NAMESPACE, false);
    }
    return prefsOpen;
}


bool LighthouseReckoning::_loadNonceCounter(uint32_t* counter) {
    if (counter == nullptr) {
        return false;
    }

    if (!prefs.isKey(NVS_KEY)) {
        *counter = 0;
        return false;
    }

    *counter = prefs.getUInt(NVS_KEY, 0);
    return true;
}


bool LighthouseReckoning::_storeNonceCounter(uint32_t counter) {
    return prefs.putUInt(NVS_KEY, counter) > 0;
}


bool LighthouseReckoning::_setNonceCounter(uint32_t counter) {
    return _storeNonceCounter(counter);
}


bool LighthouseReckoning::_resetNonceCounter() {
    return _storeNonceCounter(0);
}


// ================================================================
// RP2040 / Pico — EEPROM emulation
// ================================================================

#elif defined(ARDUINO_ARCH_RP2040) || defined(PICO_RP2040) || defined(PICO_RP2350)

#include <EEPROM.h>

static const int EEPROM_SIZE  = 32;
static const int COUNTER_ADDR = 0;


bool LighthouseReckoning::_storageInit() {
    EEPROM.begin(EEPROM_SIZE);
    return true;
}


bool LighthouseReckoning::_loadNonceCounter(uint32_t* counter) {
    if (counter == nullptr) {
        return false;
    }

    EEPROM.get(COUNTER_ADDR, *counter);

    // 0xFFFFFFFF = erased/uninitialised flash pattern → treat as "no value stored yet"
    if (*counter == 0xFFFFFFFFUL) {
        *counter = 0;
        return false;
    }

    return true;
}


bool LighthouseReckoning::_storeNonceCounter(uint32_t counter) {
    EEPROM.put(COUNTER_ADDR, counter);
    return EEPROM.commit();
}


bool LighthouseReckoning::_setNonceCounter(uint32_t counter) {
    return _storeNonceCounter(counter);
}


bool LighthouseReckoning::_resetNonceCounter() {
    return _storeNonceCounter(0);
}


// ================================================================
// nRF52 (Adafruit-based cores, e.g. Seeed XIAO nRF52840) — InternalFS / LittleFS
// Not for the Arduino mbed core (Nano 33 BLE).
// ================================================================

#elif defined(ARDUINO_ARCH_NRF52) && !defined(ARDUINO_ARCH_MBED)

#include <Adafruit_LittleFS.h>
#include <InternalFileSystem.h>

using namespace Adafruit_LittleFS_Namespace;

static const char* NONCE_FILE = "/lhr_nonce.bin";

bool LighthouseReckoning::_storageInit() {
    return InternalFS.begin();
}

bool LighthouseReckoning::_loadNonceCounter(uint32_t* counter) {
    if (counter == nullptr) {
        return false;
    }

    *counter = 0;

    File file(InternalFS);
    if (!file.open(NONCE_FILE, FILE_O_READ)) {
        return false;   // no file yet → "no value stored yet"
    }

    uint32_t value = 0;
    int bytesRead = file.read(reinterpret_cast<uint8_t*>(&value), sizeof(value));
    file.close();

    if (bytesRead != (int)sizeof(value) || value == 0xFFFFFFFFUL) {
        return false;
    }

    *counter = value;
    return true;
}

bool LighthouseReckoning::_storeNonceCounter(uint32_t counter) {
    File file(InternalFS);
    if (!file.open(NONCE_FILE, FILE_O_WRITE)) {
        return false;
    }

    file.seek(0);
    size_t written = file.write(reinterpret_cast<const uint8_t*>(&counter), sizeof(counter));
    file.close();

    return written == sizeof(counter);
}

bool LighthouseReckoning::_setNonceCounter(uint32_t counter) {
    return _storeNonceCounter(counter);
}

bool LighthouseReckoning::_resetNonceCounter() {
    return _storeNonceCounter(0);
}


#endif // board selection

#endif // LHR_ENCRYPTION_SUPPORTED