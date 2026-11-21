/**************************************************************************
 * Library:    Lighthouse Reckoning
 * File:       HomeNode.ino
 * Author:     Fynn Jannis Schulz
 * Co-Design:  Jan Schulz
 * Version:    1.3.0
 * Platform:   ESP32 + SX1262
 * Description:
 *   Home node example. Receives DATA packets from the mesh and prints
 *   source Id, TTL and payload.
 *
 * License:    MIT
 **************************************************************************/

//#define LHR_DEBUG
#include <RadioLib.h>
#include <LighthouseReckoning.h>
#include <SPI.h>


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

// ---------------- Globals ----------------
SX1262*             radio;
LighthouseReckoning lhr;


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
    lhr.handleDio1Rise();
}

void setupLoRaReceiveInterrupt() {
    pinMode(PIN_DIO1, INPUT);
    attachInterrupt(digitalPinToInterrupt(PIN_DIO1),
                     onDio1Rise,     // ISR callback for TX-done / packet reception
                     RISING);
}

// ============================================================
// LHR callback — fires whenever a DATA packet reaches Home
// ============================================================

void onDataReceived(uint8_t* buf, size_t len) {
    uint32_t sourceId =
        ((uint32_t)buf[LHR_DATA_OFFSET_SOURCE + 0] << 24) |
        ((uint32_t)buf[LHR_DATA_OFFSET_SOURCE + 1] << 16) |
        ((uint32_t)buf[LHR_DATA_OFFSET_SOURCE + 2] <<  8) |
         (uint32_t)buf[LHR_DATA_OFFSET_SOURCE + 3];

    uint8_t* payload    = buf + LHR_DATA_OFFSET_PAYLOAD;
    size_t   payloadLen = len - LHR_DATA_HEADER_LEN;

    Serial.printf("\n[HOME] Packet from 0x%08lX | TTL: %u | %u bytes\n",
        (unsigned long)sourceId,
        (unsigned)buf[LHR_DATA_OFFSET_TTL],
        (unsigned)payloadLen);

    Serial.print("[HOME] Payload: ");
    for (size_t i = 0; i < payloadLen; i++) {
        Serial.printf("%02X ", payload[i]);
    }
    Serial.println();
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

    lhr.beginAsHome(radio, getDeviceId());

    lhr.onDataReceived(onDataReceived);

    Serial.println("Setup done.");
}

void loop() {
    lhr.update();
}
