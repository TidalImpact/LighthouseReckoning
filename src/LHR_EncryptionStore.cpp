/**************************************************************************
 * Library:    Lighthouse Reckoning
 * File:       LHR_EncryptionStore.cpp
 * Author:     Fynn Jannis Schulz
 * Co-Design:  Jan Schulz
 * Version:    1.4.0
 * Platform:   ESP32 / RP2040 (Pico) / nRF52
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
static const uint32_t NVS_INVALID_COUNTER = 0xFFFFFFFFUL;


// Preferences::begin() fails when the namespace is already open, and
// enableEncryption(true) can be called repeatedly. Open it only once.
static bool prefsOpen = false;

bool LighthouseReckoning::_storageInit() {
    if (!prefsOpen) {
        prefsOpen = prefs.begin(NVS_NAMESPACE, false);
    }
    return prefsOpen;
}


lhr_err_t LighthouseReckoning::_loadNonceCounter(uint32_t* counter) {
    if (counter == nullptr) {
        return LHR_ERR_ARGS;
    }

    if (!prefs.isKey(NVS_KEY)) {
        *counter = 0;
        return LHR_OK;
    }

    // getUInt() returns the default on any read error; 0xFFFFFFFF is never a valid counter.
    uint32_t value = prefs.getUInt(NVS_KEY, NVS_INVALID_COUNTER);
    if (value == NVS_INVALID_COUNTER) {
        return LHR_ERR_STORE_READ_FAIL;
    }
    *counter = value;
    return LHR_OK;
}


bool LighthouseReckoning::_storeNonceCounter(uint32_t counter) {
    return prefs.putUInt(NVS_KEY, counter) > 0;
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


lhr_err_t LighthouseReckoning::_loadNonceCounter(uint32_t* counter) {
    if (counter == nullptr) {
        return LHR_ERR_ARGS;
    }

    EEPROM.get(COUNTER_ADDR, *counter);

    // 0xFFFFFFFF = erased/uninitialised flash pattern → treat as "no value stored yet"
    if (*counter == 0xFFFFFFFFUL) {
        *counter = 0;
    }

    return LHR_OK;
}


bool LighthouseReckoning::_storeNonceCounter(uint32_t counter) {
    EEPROM.put(COUNTER_ADDR, counter);
    return EEPROM.commit();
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

lhr_err_t LighthouseReckoning::_loadNonceCounter(uint32_t* counter) {
    if (counter == nullptr) {
        return LHR_ERR_ARGS;
    }

    *counter = 0;

    if (!InternalFS.exists(NONCE_FILE)) {
        return LHR_OK;   // no file yet → "no value stored yet"
    }

    File file(InternalFS);
    if (!file.open(NONCE_FILE, FILE_O_READ)) {
        return LHR_ERR_STORE_READ_FAIL;
    }

    uint32_t value = 0;
    int bytesRead = file.read(reinterpret_cast<uint8_t*>(&value), sizeof(value));
    file.close();

    // An unreadable or invalid counter must not restart at 0 (nonce reuse).
    if (bytesRead != (int)sizeof(value) || value == 0xFFFFFFFFUL) {
        return LHR_ERR_STORE_READ_FAIL;
    }

    *counter = value;
    return LHR_OK;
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

#else
  #error "LHR: no nonce storage backend for this platform (supported: ESP32, RP2040, nRF52 Adafruit core)"

#endif // board selection

#endif // LHR_ENCRYPTION_SUPPORTED