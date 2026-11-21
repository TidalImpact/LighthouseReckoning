/**************************************************************************
 * Library:    Lighthouse Reckoning
 * File:       SleepyNode.ino
 * Author:     Fynn Jannis Schulz
 * Co-Design:  Jan Schulz
 * Version:    1.3.0
 * Platform:   nRF52 + SX1262
 * Description:
 *   Sleepy Node example. Event-driven loop: the main loop only runs when one of
 *   three events has been flagged, so the CPU is free to sleep in between:
 *     - DIO1 interrupt (RX done / TX done)
 *     - periodic send timer (our own data)
 *     - one-shot LHR timer, armed from getNextUpdateInMs() (beacon, retry, ...)
 *
 * License:    MIT
 **************************************************************************/

//#define LHR_DEBUG
#include <RadioLib.h>
#include <LighthouseReckoning.h>
#include <SPI.h>
#if __has_include(<Adafruit_TinyUSB.h>)
  #include <Adafruit_TinyUSB.h>   // USB serial on Adafruit-based cores
#endif


// ---------------- Pins ----------------
#define PIN_CS          D4
#define PIN_DIO1        D1
#define PIN_RST         D2
#define PIN_BUSY        D3

// ---------------- LoRa radio settings ----------------
constexpr float    LORA_FREQ     = 868.0;
constexpr float    LORA_BW       = 125.0;
constexpr uint8_t  LORA_SF       = 9;
constexpr uint8_t  LORA_CR       = 8;
constexpr uint8_t  LORA_SYNC     = 0xA4;
constexpr int8_t   LORA_POWER    = 22;
constexpr uint16_t LORA_PREAMBLE = 16;
constexpr bool     LORA_CRC      = true;
constexpr bool     LORA_LDRO     = false;

constexpr unsigned long SEND_INTERVAL_MS = 10000;

// ---------------- Globals ----------------
SX1262*             radio;
LighthouseReckoning lhr;

// Event flags. The ISR and the timer callbacks only raise a flag,
// loop() does the work.
volatile bool dio1Triggered = false;   // DIO1 interrupt (RX done / TX done)
volatile bool sendTimerWake = false;   // periodic send timer fired
volatile bool lhrTimerWake  = false;   // LHR needs update() again


// ============================================================
// Setup helpers
// ============================================================

void startSPILora() {
    SPI.begin();
}

void configureLoraRadio() {
    radio->setFrequency(LORA_FREQ);
    radio->setBandwidth(LORA_BW);
    radio->setSpreadingFactor(LORA_SF);
    radio->setCodingRate(LORA_CR);
    radio->setSyncWord(LORA_SYNC);
    radio->setOutputPower(LORA_POWER);
    radio->setPreambleLength(LORA_PREAMBLE);
    radio->setCRC(LORA_CRC);
    Serial.println("LoRa configured.");
}

uint32_t getDeviceId() {
    // Factory-programmed 64-bit unique device ID (FICR), folded to 32 bits.
    return NRF_FICR->DEVICEID[0] ^ NRF_FICR->DEVICEID[1];
}

// ── ISR ──────────────────────────────────────────────────────
void onDio1Rise() {
    lhr.handleDio1Rise();   // hand the event to LHR (safe from ISR context)
    dio1Triggered = true;   // flag the event, loop() calls update()
}

void setupLoRaReceiveInterrupt() {
    pinMode(PIN_DIO1, INPUT);
    attachInterrupt(digitalPinToInterrupt(PIN_DIO1),
                     onDio1Rise,     // ISR callback for TX-done / packet reception
                     RISING);
}

// ============================================================
// Timers
// ============================================================
// Two timers wake the main loop, together with the DIO1 interrupt:
//   - sendTimer: periodic, fires every SEND_INTERVAL_MS (our own data).
//   - lhrTimer:  one-shot, re-armed after every update() to fire when
//                LHR needs update() again (beacon, retry, TX watchdog).
// The callbacks only raise a flag, the work happens in loop().

SoftwareTimer sendTimer;
SoftwareTimer lhrTimer;

void sendTimerCallback(TimerHandle_t timerId) {
    sendTimerWake = true;
}

void lhrTimerCallback(TimerHandle_t timerId) {
    lhrTimerWake = true;
}

// Arms the one-shot LHR timer. 0 ms means "update() is due right now".
void armLhrTimer(unsigned long ms) {
    lhrTimer.stop();            // harmless if it is not running
    if (ms == 0) {
        lhrTimerWake = true;
        return;
    }
    lhrTimer.setPeriod(ms);
    lhrTimer.start();
}

void setupTimers() {
    sendTimer.begin(SEND_INTERVAL_MS, sendTimerCallback);          // repeating
    lhrTimer.begin(1000, lhrTimerCallback, NULL, false);           // one-shot
    sendTimer.start();
    lhrTimerWake = true;        // run the first update() right away
}


// ============================================================
// Setup / loop
// ============================================================

void setup() {
    Serial.begin(115200);
    unsigned long t = millis();
    while (!Serial && millis() - t < 5000) { delay(10); }   // waits for USB serial, max. 5 s

    startSPILora();

    // Create radio module
    radio = new SX1262(new Module(PIN_CS, PIN_DIO1, PIN_RST, PIN_BUSY));

    int state = radio->begin(LORA_FREQ);
    Serial.print("Init: ");
    Serial.println(state);
    if (state != RADIOLIB_ERR_NONE) {
        Serial.println("Initialization failed! Check the wiring and power supply.");
        while (true) { delay(1000); }
    }
    configureLoraRadio();

    setupLoRaReceiveInterrupt();

    // Encryption example
    const uint8_t encryptionKey[16] = {
        0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08,
        0x09, 0x0A, 0x0B, 0x0C, 0x0D, 0x0E, 0x0F, 0x10
    };

    lhr.setEncryptionKey(encryptionKey, sizeof(encryptionKey));

    // Enable encryption by uncommenting the following lines:
    // lhr_err_t encErr = lhr.enableEncryption(true);
    // Serial.printf("enableEncryption() -> %d\n", encErr);

    lhr.beginAsNode(radio, getDeviceId());

    setupTimers();

    Serial.println("Setup done.");
}

void loop() {
    // Nothing flagged: nothing to do. The CPU may sleep here (e.g. WFI).
    if (!dio1Triggered && !sendTimerWake && !lhrTimerWake) {
        delay(1);   // yield: FreeRTOS idle task sleeps until the next interrupt
        return;
    }

    // 1. LHR work: received packets, TX completion, beacons, retries.
    //    Flags are cleared BEFORE update(), so an event that arrives while
    //    update() is running is kept for the next loop() pass.
    dio1Triggered = false;
    lhrTimerWake  = false;
    lhr.update();

    // 2. Own job: the send timer fired.
    if (sendTimerWake) {
        sendTimerWake = false;

        // Random test payload
        uint8_t payload[16];
        for (uint8_t i = 0; i < sizeof(payload); i++) {
            payload[i] = random(0, 256);
        }

        lhr_err_t result = lhr.sendData(payload, sizeof(payload));
        Serial.printf("sendData() -> %d\n", result);
    }

    // 3. Arm the one-shot timer for the next time LHR needs update().
    armLhrTimer(lhr.getNextUpdateInMs());
}
