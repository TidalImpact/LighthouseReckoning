/**************************************************************************
 * Library:    Lighthouse Reckoning
 * File:       SleepyNode.ino
 * Author:     Fynn Jannis Schulz
 * Co-Design:  Jan Schulz
 * Version:    1.3.0
 * Platform:   ESP32 + SX1262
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
#include <esp_timer.h>


// ---------------- Pins ----------------
#define LORA_MISO_PIN   16
#define LORA_MOSI_PIN   8
#define LORA_SCK_PIN    18
#define PIN_CS          17
#define PIN_DIO1        13
#define PIN_RST         11
#define PIN_BUSY        12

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
    SPI.begin(LORA_SCK_PIN, LORA_MISO_PIN, LORA_MOSI_PIN);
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
    uint64_t mac = ESP.getEfuseMac();
    return (uint32_t)(mac >> 32) ^ (uint32_t)(mac & 0xFFFFFFFF);
}

// ── ISR ──────────────────────────────────────────────────────
void IRAM_ATTR onDio1Rise() {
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

esp_timer_handle_t sendTimer;
esp_timer_handle_t lhrTimer;

void sendTimerCallback(void* arg) {
    sendTimerWake = true;
}

void lhrTimerCallback(void* arg) {
    lhrTimerWake = true;
}

// Arms the one-shot LHR timer. 0 ms means "update() is due right now".
void armLhrTimer(unsigned long ms) {
    esp_timer_stop(lhrTimer);   // harmless if it is not running
    if (ms == 0) {
        lhrTimerWake = true;
        return;
    }
    esp_timer_start_once(lhrTimer, (uint64_t)ms * 1000ULL);
}

void setupTimers() {
    esp_timer_create_args_t args = {};

    args.callback = sendTimerCallback;
    args.name     = "lhr_send";
    esp_timer_create(&args, &sendTimer);

    args.callback = lhrTimerCallback;
    args.name     = "lhr_update";
    esp_timer_create(&args, &lhrTimer);

    esp_timer_start_periodic(sendTimer, (uint64_t)SEND_INTERVAL_MS * 1000ULL);
    lhrTimerWake = true;        // run the first update() right away
}


// ============================================================
// Setup / loop
// ============================================================

void setup() {
    Serial.begin(115200);
    delay(3000);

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
        delay(1);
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
