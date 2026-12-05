/**************************************************************************
 * Library:    Lighthouse Reckoning
 * File:       LHR_Routing.h
 * Author:     Fynn Jannis Schulz
 * Co-Design:  Jan Schulz
 * Version:    1.3.0
 * Platform:   Any (Arduino / RP2040 / ESP32)
 * Description:
 *   Neighbor table management and next-hop selection logic.
 *   Maintains per-neighbor RSSI and hop-count, and selects
 *   the best relay toward the Home node.
 *
 *
 * License:    MIT
 **************************************************************************/

#pragma once

#ifdef ARDUINO
  #include <Arduino.h>
#else
  #include <stdint.h>
  #include <stddef.h>
#endif

#include "LHR_TypeDef.h"
#include "LHR_Packet.h"


// ================================================================
// Neighbor Table Configuration
// ================================================================

#ifndef LHR_MAX_NEIGHBORS
  // Max entries in neighbor table. Each entry is sizeof(lhr_neighbor_t)
  // (about 24 bytes on 32-bit targets) — 8 entries cost about 192 bytes RAM. Reduce on
  // memory-constrained targets (e.g. AVR) via a project-level #define
  // before including this header.
  #define LHR_MAX_NEIGHBORS (8)  // Max entries in neighbor table
#endif

#ifndef LHR_NEIGHBOR_TIMEOUT_BEACONS
  // Number of missed beacon intervals before a neighbor is considered stale.
  // Actual timeout in ms = _beaconIntervalMs * LHR_NEIGHBOR_TIMEOUT_BEACONS
  // (see _pruneStaleNeighbors() in LHR_Routing.cpp).
  #define LHR_NEIGHBOR_TIMEOUT_BEACONS (3)
#endif


#ifndef LHR_LINK_SMOOTHING_DIV
  // Diagnostic RSSI/SNR averages per neighbor: new = old + (sample - old) / DIV.
  #define LHR_LINK_SMOOTHING_DIV (4)
#endif

#ifndef LHR_LINK_ACK_WINDOW
  // Per-neighbor DATA/DATA_RES counters are halved when this many DATA
  // transmissions have been counted, so old results fade out.
  #define LHR_LINK_ACK_WINDOW (32)
#endif


// ================================================================
// Neighbor Entry
// ================================================================

typedef struct {
    uint32_t Id;                  // Neighbor device ID (4 bytes)
    uint8_t  hops_to_home;        // How many hops this neighbor is from Home
    uint8_t  acks_sent;           // DATA transmissions to this neighbor in the current window
    uint8_t  acks_received;       // ... of which were confirmed by a DATA_RES from it
    float    rssi;                // Signal strength in dBm (last NDAT, used for selection)
    float    rssi_avg;            // Smoothed RSSI in dBm (diagnostics only)
    float    snr_avg;             // Smoothed SNR in dB (diagnostics only)
    unsigned long last_seen_ms;   // Timestamp of last received NDAT (millis)
} lhr_neighbor_t;