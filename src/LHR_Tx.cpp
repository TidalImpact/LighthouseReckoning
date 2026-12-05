/**************************************************************************
 * Library:    Lighthouse Reckoning
 * File:       LHR_Tx.cpp
 * Author:     Fynn Jannis Schulz
 * Co-Design:  Jan Schulz
 * Version:    1.3.0
 * Platform:   Any (Arduino / RP2040 / ESP32)
 * Description:
 *   Radio transmission primitives, beacon/RFCN/NDAT sending, DATA packet
 *   forwarding, and the DATA_RES retry/confirmation state machine.
 *
 * License:    MIT
 **************************************************************************/

#include "LighthouseReckoning.h"


// ================================================================
// Pseudorandom number generator
// ================================================================

// Generates a random value.
// Value in the range [min, max).
uint32_t LighthouseReckoning::_random(uint32_t min, uint32_t max) {
    if (max <= min) return min;
    _randState ^= _randState << 13;
    _randState ^= _randState >> 17;
    _randState ^= _randState <<  5;
    return min + (_randState % (max - min));
}


// ================================================================
// Radio primitives
// ================================================================

lhr_tx_result_t LighthouseReckoning::_transmit(const uint8_t* buf, size_t len) {
    if (_txInProgress) {
        return LHR_TX_RADIO_WORKING;
    }

    LHR_DEBUG_PRINT("[TX] Raw Packet (");
    LHR_DEBUG_PRINT("%u", (unsigned int)len);
    LHR_DEBUG_PRINTLN(" bytes):");

    for (size_t i = 0; i < len; i++) {
        if (buf[i] < 0x10) {
            LHR_DEBUG_PRINT("0");
        }
        LHR_DEBUG_PRINT("%02X", buf[i]);
        LHR_DEBUG_PRINT(" ");
    }
    LHR_DEBUG_PRINTLN();

    if (_useDutyCycleLimit) {
        _updateDutyCycleWindow();
        unsigned long airtimeMs = (unsigned long)(_radio->getTimeOnAir(len) / 1000);
        if (_dutyCycleRemainingMs() == 0 || _dutyCycleRemainingMs() < airtimeMs) {
            LHR_DEBUG_PRINTLN("[DUTY] Over budget, skipping transmit");
            _startReceive();
            return LHR_TX_DUTY_CYCLE;
        }
    }
    _working        = true;
    // Channel Activity Detection (CAD): avoid transmitting over active traffic.
    int16_t cadState = _radio->scanChannel();
    if (cadState != RADIOLIB_CHANNEL_FREE) {
        LHR_DEBUG_PRINTLN("[TX] Channel busy, skipping this attempt");
        _working = false;
        _startReceive();
        return LHR_TX_CHANNEL_BUSY;   // existing retry timers will naturally try again later
    }
    _txInProgress   = true;
    _txStartMs      = LHR_MILLIS();
    int16_t state   = _radio->startTransmit(buf, len);
    _lastRadioError = state;
    if (state != RADIOLIB_ERR_NONE) {
        _txInProgress = false;
        _working = false;
        _startReceive();
        return LHR_TX_RADIO_ERROR;
    }
    _recordDutyCycleUsage(len);     // Append the used Airtime to the Limit

    return LHR_TX_OK;   // TX is now in flight; completion handled in update()
}

void LighthouseReckoning::_finishTx() {
    _radio->finishTransmit();
    _txInProgress = false;
    _txDone       = false;
    _working      = false;
    _startReceive();
}

void LighthouseReckoning::_startReceive() {
    _radio->startReceive();
}


// ================================================================
// Beacon Handling
// ================================================================

void LighthouseReckoning::_sendBeacon() {
    if (_role == LHR_ROLE_HOME) {
        _sendNDAT();                // Home always advertises hops=0, anchoring the mesh
    }
    else if (_role == LHR_ROLE_NODE) {
        if (_hopsToHome != LHR_HOPS_NO_ROUTE) {
            _sendNDAT();        // We have a route — advertise it periodically
        }
        else {
            _sendRFCN();        // No route yet — actively ask neighbors instead of waiting
        }
    }
}

// Returns true if the RFCN went out (transmission started), false otherwise.
bool LighthouseReckoning::_sendRFCN() {
#if LHR_ENCRYPTION_SUPPORTED
    if (_encryptionEnabled) {
        uint8_t buf[LHR_RFCN_ENC_LEN];
        lhr_err_t err = _buildEncryptedRFCN(buf);
        if (err != LHR_OK) {
            LHR_DEBUG_PRINTLN("[RFCN] Encrypted build failed, err=%d", err);
            return false;
        }
        return _transmit(buf, LHR_RFCN_ENC_LEN) == LHR_TX_OK;
    }
#endif // LHR_ENCRYPTION_SUPPORTED
    uint8_t buf[LHR_RFCN_LEN] = { LHR_START_BYTE, LHR_PKT_RFCN };
    return _transmit(buf, LHR_RFCN_LEN) == LHR_TX_OK;
    // RFCN is sent immediately (no jitter needed — it's a request, not an advertisement)
}

// _sendNDAT schedules a non-blocking jitter delay instead of calling
// delay() directly. The actual transmission happens in update() once
// _ndatJitterMs has elapsed.
void LighthouseReckoning::_sendNDAT() {
    _ndatScheduledMs = LHR_MILLIS();
    _ndatJitterMs    = _random(0, LHR_NDAT_JITTER_MAX_MS + 1);  // 0-500ms random delay to reduce
                                                                // collision probability when multiple
                                                                // neighbors respond to the same
                                                                // beacon/RFCN simultaneously
    _ndatPending     = true;
}

// _rescheduleNdat is called when an NDAT transmit attempt did not go out.
// It keeps the NDAT pending, picks a new send time (random jitter plus a
// minimum wait that depends on why it failed) and gives up after
// LHR_NDAT_MAX_ATTEMPTS failures. The time is stored in the same fields
// update() and getNextUpdateInMs() already use, so sleepy nodes wake up
// in time for the retry.
void LighthouseReckoning::_rescheduleNdat(lhr_tx_result_t result) {
    // Not counted as failures: the radio was still busy with an earlier TX,
    // and a duty-cycle wait is not an error, only a delay until the window resets.
    if (result != LHR_TX_RADIO_WORKING && result != LHR_TX_DUTY_CYCLE) {
        if (++_ndatAttempts >= LHR_NDAT_MAX_ATTEMPTS) {
            LHR_DEBUG_PRINTLN("[NDAT] Giving up after %u failed attempts", (unsigned int)_ndatAttempts);
            _ndatPending  = false;
            _ndatAttempts = 0;
            return;
        }
    }

    _sendNDAT();    // pending = true, scheduled = now, random jitter 0-500 ms

    switch (result) {
        case LHR_TX_CHANNEL_BUSY:
            _ndatJitterMs += LHR_NDAT_BUSY_BACKOFF_MS;
            break;
        case LHR_TX_RADIO_ERROR:
            _ndatJitterMs += LHR_NDAT_ERROR_BACKOFF_MS;
            break;
        case LHR_TX_DUTY_CYCLE:
            _ndatJitterMs += _dutyCycleWindowRemainingMs();
            break;
        default:        // LHR_TX_RADIO_WORKING: jitter only
            break;
    }

    LHR_DEBUG_PRINTLN("[NDAT] Retry in %lu ms (result=%d)", _ndatJitterMs, (int)result);
}

void LighthouseReckoning::_ndatDone(bool sent) {
    _ndatPending  = false;
    _ndatAttempts = 0;
    if (sent) {
        unsigned long now = LHR_MILLIS();

        if (_hopsToHome == LHR_HOPS_NO_ROUTE && _lastAdvertisedHops != LHR_HOPS_NO_ROUTE) {
            _holdDownHops    = _lastAdvertisedHops;
            _holdDownUntilMs = now + _holdDownWindowMs();
            _holdDownActive  = true;
        }
        _lastTriggeredNdatMs = now;
        _lastAdvertisedHops  = _hopsToHome;     // Store the last advertised hop count to detect changes and advertise a new route faster when the current route changes.
    }
}

lhr_update_result_t LighthouseReckoning::_sendPendingNdat() {
    // No route to Home. Skip NDAT because it provides no useful
    // routing information and only wastes airtime.
    if (_hopsToHome == LHR_HOPS_NO_ROUTE && _lastAdvertisedHops == LHR_HOPS_NO_ROUTE) {
        LHR_DEBUG_PRINTLN("[UPDATE] NDAT skipped (no route)");
        _ndatDone(false);
        return LHR_UPDATE_IDLE;
    }

    #if LHR_ENCRYPTION_SUPPORTED
        if (_encryptionEnabled) {
            uint8_t buf[LHR_NDAT_ENC_LEN];
            lhr_err_t err = _buildEncryptedNDAT(buf);
            if (err != LHR_OK) {
                LHR_DEBUG_PRINTLN("[NDAT] Encrypted build failed, err=%d", err);
                _ndatDone(false);
                return LHR_UPDATE_TX_ERROR;
            }
            lhr_tx_result_t txr = _transmit(buf, LHR_NDAT_ENC_LEN);
            if (txr != LHR_TX_OK) {
                _rescheduleNdat(txr);
                return LHR_UPDATE_TX_ERROR;
            }
            _ndatDone(true);
            return LHR_UPDATE_TX_NDAT;
        }
    #endif // LHR_ENCRYPTION_SUPPORTED

    uint8_t buf[LHR_NDAT_LEN];
    _buildNDAT(buf);
    lhr_tx_result_t txr = _transmit(buf, LHR_NDAT_LEN);
    if (txr != LHR_TX_OK) {
        _rescheduleNdat(txr);
        return LHR_UPDATE_TX_ERROR;
    }
    _ndatDone(true);
    return LHR_UPDATE_TX_NDAT;
}


// ================================================================
// ACK Handling
// ================================================================

void LighthouseReckoning::_sendDATARES(uint32_t receiverId, uint8_t seqNum) {
#if LHR_ENCRYPTION_SUPPORTED
    if (_encryptionEnabled) {
        uint8_t buf[LHR_DATARES_ENC_LEN];
        lhr_err_t err = _buildEncryptedDATARES(buf, receiverId, seqNum);
        if (err != LHR_OK) {
            LHR_DEBUG_PRINTLN("[DATA_RES] Encrypted build failed, err=%d", err);
            return;
        }
        _transmit(buf, LHR_DATARES_ENC_LEN);
        return;
    }
#endif // LHR_ENCRYPTION_SUPPORTED
    uint8_t buf[LHR_DATA_RES_LEN];
    _buildDATARES(buf, receiverId, seqNum);
    _transmit(buf, LHR_DATA_RES_LEN);
}


// Refuses a DATA packet we cannot forward: an NDAT with hops 255 goes out where
// the DATA_RES would have gone. Sent immediately, without NDAT jitter, and it
// does not touch the NDAT bookkeeping (_ndatPending, _lastAdvertisedHops).
void LighthouseReckoning::_sendNdatNack() {
#if LHR_ENCRYPTION_SUPPORTED
    if (_encryptionEnabled) {
        uint8_t buf[LHR_NDAT_ENC_LEN];
        lhr_err_t err = _buildEncryptedNDAT(buf);
        if (err != LHR_OK) {
            LHR_DEBUG_PRINTLN("[NDAT] Encrypted NACK build failed, err=%d", err);
            return;
        }
        _transmit(buf, LHR_NDAT_ENC_LEN);
        return;
    }
#endif // LHR_ENCRYPTION_SUPPORTED
    uint8_t buf[LHR_NDAT_LEN];
    _buildNDAT(buf);
    _transmit(buf, LHR_NDAT_LEN);
}


// ================================================================
// Packet Forwarding
// ================================================================

void LighthouseReckoning::_forwardDataPacket() {
    if (_forwardLen < LHR_DATA_HEADER_LEN) {
        return;
    }
    // Only transmit if a valid next-hop neighbor is available.
    // LHR_FORBIDDEN_NODE_ID (0x00000000) is reserved as the invalid node Id.
    if (_bestNeighborId == LHR_FORBIDDEN_NODE_ID) {
        LHR_DEBUG_PRINTLN("[FWD] Not forwarding to 0x%08X ttl=%d", _bestNeighborId, _forwardBuf[LHR_DATA_OFFSET_TTL]);
        return;
    }

    // Every wire packet — encrypted or plain — is assembled into this SEPARATE
    // output buffer instead of _forwardBuf directly. This is a safety measure,
    // not just an encryption-specific need: _forwardBuf is our internal/persistent
    // handle for the packet (kept alive across the whole retry state machine in
    // _confirmDataRes()), so it must stay untouched in its plaintext layout no
    // matter what we do to build the actual bytes going out over the radio.
    //
    // This matters most for encryption, since _buildEncryptedDataPacket() would
    // otherwise overwrite plaintext header/payload fields with ciphertext/wirecounter/
    // MIC bytes — and because this function can run multiple times for the same
    // packet (initial send + resends), any later resend would then encrypt garbage
    // instead of the original data. But even in the unencrypted branch we copy into
    // transmissionBuf rather than pointing _transmit() at _forwardBuf directly, to
    // keep _forwardBuf's role consistent and not rely on "it happens to be safe
    // in this branch" reasoning that could break the next time this code changes.
    uint8_t transmissionBuf[LORA_PHY_MAX_PACKET_SIZE];
    size_t transmissionBufLen = 0;

    // Set Sender Id (6..9) — this is OUR Id now (we're forwarding the hop),
    // distinct from _lastPacketSenderId below, which is the neighbor that
    // sent US this packet (used only for loop-avoidance, not written to the header).
    _forwardBuf[LHR_DATA_OFFSET_SENDER + 0] = (_deviceId >> 24) & 0xFF;
    _forwardBuf[LHR_DATA_OFFSET_SENDER + 1] = (_deviceId >> 16) & 0xFF;
    _forwardBuf[LHR_DATA_OFFSET_SENDER + 2] = (_deviceId >>  8) & 0xFF;
    _forwardBuf[LHR_DATA_OFFSET_SENDER + 3] = (_deviceId >>  0) & 0xFF;

    // Avoid forwarding-loops: if our best route toward Home happens to be
    // the same node that just sent us this packet, sending it straight
    // back would create an immediate loop. In that case we fall back to
    // the second-best neighbor instead — unless it's the only neighbor we
    // have, in which case there is no alternative and we send back anyway.

    // Set Receiver Id (10..13)
    if (_lastPacketSenderId != _bestNeighborId) {
      _forwardBuf[LHR_DATA_OFFSET_RECEIVER + 0] = (_bestNeighborId >> 24) & 0xFF;
      _forwardBuf[LHR_DATA_OFFSET_RECEIVER + 1] = (_bestNeighborId >> 16) & 0xFF;
      _forwardBuf[LHR_DATA_OFFSET_RECEIVER + 2] = (_bestNeighborId >>  8) & 0xFF;
      _forwardBuf[LHR_DATA_OFFSET_RECEIVER + 3] = (_bestNeighborId >>  0) & 0xFF;
    }
    else if (_lastPacketSenderId == _bestNeighborId) {
      if (_neighborCount == 1) {
        _forwardBuf[LHR_DATA_OFFSET_RECEIVER + 0] = (_bestNeighborId >> 24) & 0xFF;
        _forwardBuf[LHR_DATA_OFFSET_RECEIVER + 1] = (_bestNeighborId >> 16) & 0xFF;
        _forwardBuf[LHR_DATA_OFFSET_RECEIVER + 2] = (_bestNeighborId >>  8) & 0xFF;
        _forwardBuf[LHR_DATA_OFFSET_RECEIVER + 3] = (_bestNeighborId >>  0) & 0xFF;
      }
      else {
        _forwardBuf[LHR_DATA_OFFSET_RECEIVER + 0] = (_secondBestNeighborId >> 24) & 0xFF;
        _forwardBuf[LHR_DATA_OFFSET_RECEIVER + 1] = (_secondBestNeighborId >> 16) & 0xFF;
        _forwardBuf[LHR_DATA_OFFSET_RECEIVER + 2] = (_secondBestNeighborId >>  8) & 0xFF;
        _forwardBuf[LHR_DATA_OFFSET_RECEIVER + 3] = (_secondBestNeighborId >>  0) & 0xFF;
      }
    }

    _pendingAckSeqNum = _forwardBuf[LHR_DATA_OFFSET_SEQ_NUM];

    const uint32_t nextHopId =
        ((uint32_t)_forwardBuf[LHR_DATA_OFFSET_RECEIVER + 0] << 24) |
        ((uint32_t)_forwardBuf[LHR_DATA_OFFSET_RECEIVER + 1] << 16) |
        ((uint32_t)_forwardBuf[LHR_DATA_OFFSET_RECEIVER + 2] <<  8) |
         (uint32_t)_forwardBuf[LHR_DATA_OFFSET_RECEIVER + 3];

#if LHR_ENCRYPTION_SUPPORTED
    if (_encryptionEnabled) {
        uint32_t receiverId =
            ((uint32_t)_forwardBuf[LHR_DATA_OFFSET_RECEIVER + 0] << 24) |
            ((uint32_t)_forwardBuf[LHR_DATA_OFFSET_RECEIVER + 1] << 16) |
            ((uint32_t)_forwardBuf[LHR_DATA_OFFSET_RECEIVER + 2] <<  8) |
             (uint32_t)_forwardBuf[LHR_DATA_OFFSET_RECEIVER + 3];
        uint32_t sourceId =
            ((uint32_t)_forwardBuf[LHR_DATA_OFFSET_SOURCE + 0] << 24) |
            ((uint32_t)_forwardBuf[LHR_DATA_OFFSET_SOURCE + 1] << 16) |
            ((uint32_t)_forwardBuf[LHR_DATA_OFFSET_SOURCE + 2] <<  8) |
             (uint32_t)_forwardBuf[LHR_DATA_OFFSET_SOURCE + 3];
        size_t   payloadLen  = _forwardLen - LHR_DATA_HEADER_LEN;
        lhr_err_t err = _buildEncryptedDataPacket(transmissionBuf, receiverId, sourceId, _forwardBuf[LHR_DATA_OFFSET_TTL], _forwardBuf[LHR_DATA_OFFSET_SEQ_NUM], &_forwardBuf[LHR_DATA_OFFSET_PAYLOAD], payloadLen);
        if (err != LHR_OK) {
            LHR_DEBUG_PRINTLN("[DATA] Encrypted build failed, err=%d", err);
            return;
        }
        transmissionBufLen = LHR_DATA_HEADER_ENC_LEN + payloadLen;
    } else
#endif
    {
        transmissionBufLen = _forwardLen;
        memcpy(transmissionBuf, _forwardBuf, transmissionBufLen);
    }

    if (_transmit(transmissionBuf, transmissionBufLen) == LHR_TX_OK) {
        _noteDataSent(nextHopId);
    }
}   


// ================================================================
// Retry / confirmation state machine
// ================================================================

// Verdict on the next hop once the RFCN wait has elapsed.
void LighthouseReckoning::_judgeNextHop(unsigned long now) {
    // Was the next hop heard (any NDAT, e.g. the answer to our RFCN) since this
    // cycle started?
    int nextHopIdx = _findNeighbor(_bestNeighborId);
    bool nextHopHeard = false;
    if (nextHopIdx >= 0) {
        unsigned long sinceHeard = now - _neighbors[nextHopIdx].last_seen_ms;
        if ((long)sinceHeard < 0) {
            sinceHeard = 0;         // refreshed a moment after 'now' was taken
        }
        nextHopHeard = (sinceHeard < (now - _dataResStartTime));
    }

    if (!_cycleProbeSent || _bestNeighborId == LHR_FORBIDDEN_NODE_ID) {
        // The neighbors never had a chance to answer, so their silence proves nothing.
        LHR_DEBUG_PRINTLN("[RETRY] No verdict on the next hop (RFCN not sent or no next hop)");
        return;
    }
    if (nextHopHeard) {
        return;
    }

    bool hasAlternative = (_secondBestNeighborId != _bestNeighborId);
    bool lastCycle      = (_localRetryCount >= _maxLocalRetries);

    if (hasAlternative) {
        LHR_DEBUG_PRINTLN("[RETRY] Next hop 0x%08X silent, switching to 0x%08X", _bestNeighborId, _secondBestNeighborId);
        _removeNeighbor(_bestNeighborId);
        _recomputeRoute();
    }
    else if (lastCycle) {
        LHR_DEBUG_PRINTLN("[RETRY] Next hop 0x%08X silent in the last cycle, route lost", _bestNeighborId);
        _resetNeighborTable();              // hops -> 255
        _sendNdatIfNeeded();                // advertises 255 once
    }
    // else: no alternative yet, try the same next hop again in the next cycle
}


// Retry cycle:
// 1. Initial DATA transmission starts the ACK timer.
// 2. After _dataResendDelayMs without DATA_RES, resend the packet.
// 3. At _dataResendDelayMs*2 after the cycle start, send RFCN. It asks neighbors to
//    answer with an NDAT, which doubles as a liveness probe for the next hop.
// 4. Wait for NDAT responses. If the next hop was not heard since the cycle
//    started: switch to the alternative next hop if there is one; otherwise keep
//    trying the same one until the last cycle, where the route is declared lost
//    (neighbor table cleared, 255 advertised). Then restart the cycle.
// 5. Stop after _maxLocalRetries attempts.
lhr_update_result_t LighthouseReckoning::_confirmDataRes() {
    unsigned long now = LHR_MILLIS();
    // --- Initial send ---
    if (_retryPhase == RETRY_IDLE) {
        LHR_DEBUG_PRINTLN("[RETRY] Initial send");
        _localRetryCount++;
        if (_localRetryCount > _maxLocalRetries) {
            LHR_DEBUG_PRINTLN("[RETRY] Max local retries reached, dropping packet");
            _resetDataResState();
#ifdef LHR_ENABLE_OWN_DATA_BUFFER
            _startNextOwnData();
#endif
            return LHR_UPDATE_TX_DATA_FAILED;
        }
        _retryPhase = RETRY_SENT;
        _dataResStartTime = now;
        _rfcnSendTime = 0;
        _cycleProbeSent = false;
        _forwardDataPacket();
    }

    // The neighbor table is deliberately NOT cleared here: clearing would lift the
    // "strictly closer than we were" rule for whoever answers first. The verdict on
    // the next hop is made later in _judgeNextHop(). Known limitation: a next hop that
    // is busy itself sends no NDAT and can be judged silent.
    if (_retryPhase != RETRY_RFCN_WAIT && (now - _dataResStartTime >= _rfcnDelayMs())) {
        LHR_DEBUG_PRINTLN("[RETRY] Timeout, sending RFCN");
        _cycleProbeSent = _sendRFCN();

        _retryPhase = RETRY_RFCN_WAIT;
        _rfcnSendTime = now;
    }

    // --- Non-blocking RFCN Wait & Resend ---
    if (_retryPhase == RETRY_RFCN_WAIT && (now - _rfcnSendTime >= _rfcnWaitDelayMs)) {
        LHR_DEBUG_PRINTLN("[RETRY] RFCN wait elapsed, checking next hop");
        _judgeNextHop(now);

        // _forwardDataPacket() is intentionally not called here — resetting
        // state below restarts the send/wait cycle on the next update()
        _endRetryCycle();
        return LHR_UPDATE_IDLE;
    }

    // --- First resend phase (before RFCN) ---
    if (_retryPhase == RETRY_SENT && (now - _dataResStartTime >= _dataResendDelayMs)) {
        LHR_DEBUG_PRINTLN("[RETRY] Resend attempt");
        _forwardDataPacket();
        _retryPhase = RETRY_RESENT;
    }
    return LHR_UPDATE_IDLE;
}


// ================================================================
// State Management
// ================================================================

// Ends the current send/wait cycle. Does not touch the retry counter or _waitingForDataRes.
void LighthouseReckoning::_endRetryCycle() {
    _retryPhase         = RETRY_IDLE;
    _dataResStartTime   = 0;
    _rfcnSendTime       = 0;
}

// Clears DATA_RES retry state.
// Called after successful ACK reception, after giving up retries and from _reset().
// Does not start the next own packet, see _startNextOwnData().
void LighthouseReckoning::_resetDataResState() {
    _endRetryCycle();
    _localRetryCount    = 0;
    _waitingForDataRes  = false;
    _cycleProbeSent     = false;
}

// Builds an own DATA packet from the application payload, stores it in the forward
// buffer and records that it originates here. The caller still has to set
// _waitingForDataRes to start the send/wait cycle.
void LighthouseReckoning::_queueOwnPacket(const uint8_t* payload, size_t len, uint8_t ttl) {
    uint8_t buf[LHR_DATA_HEADER_LEN + LHR_MAX_PAYLOAD];
    _buildDataHeader(buf, ttl);
    memcpy(&buf[LHR_DATA_OFFSET_PAYLOAD], payload, len);

    _storeForwardPacket(buf, LHR_DATA_HEADER_LEN + len);    // Always use Plain layout, regardless of encryption
    _lastPacketSenderId = LHR_FORBIDDEN_NODE_ID;            // Set to the forbidden Id (never a real neighbor) so that
                                                            // _forwardDataPacket()'s loop-avoidance check (_lastPacketSenderId ==
                                                            // _bestNeighborId) never accidentally triggers for a packet we
                                                            // originated ourselves — that check exists only to avoid sending a
                                                            // *forwarded* packet back to the neighbor that just sent it to us.
}

#ifdef LHR_ENABLE_OWN_DATA_BUFFER
// Moves the queued own packet (if any) into the forward buffer and starts its
// send/wait cycle. Called after a confirmed or given-up packet.
void LighthouseReckoning::_startNextOwnData() {
    if (!_ownDataPending) {
        return;
    }
    _queueOwnPacket(_ownDataBuf, _ownDataLen, _ownDataTtl);
    _ownDataPending    = false;
    _waitingForDataRes = true;
}
#endif


// ================================================================
// Experimental Features
// ================================================================

// Hop metadata TLV layout appended to forwarded DATA packets (test/debug only):
//   [0]     Tag        = LHR_HOP_META_TAG (0x70)
//   [1]     Value len  = LHR_HOP_META_VLEN (6)
//   [2..5]  Relay device Id (little-endian, unlike the big-endian Ids
//           used elsewhere in the header — historical inconsistency,
//           not intentional)
//   [6]     RSSI magnitude (abs value, clamped to 0-255, sign implied negative)
//   [7]     SNR (signed, clamped to int8 range)
void LighthouseReckoning::_appendHopMetadata(float rssi, float snr) {
    if (!_routingDataEnabled) return;

    size_t maxLen = LORA_PHY_MAX_PACKET_SIZE;
#if LHR_ENCRYPTION_SUPPORTED
    if (_encryptionEnabled) {
        maxLen = LHR_DATA_HEADER_LEN + LHR_MAX_PAYLOAD_ENC;
    }
#endif
    if (_forwardLen + LHR_HOP_META_LEN > maxLen) {
        LHR_DEBUG_PRINTLN("[FWD] No space for hop metadata, skipped");
        return;
    }

    float rssiAbs = -rssi;
    if (rssiAbs <   0) rssiAbs = 0;
    if (rssiAbs > 255) rssiAbs = 255;
    uint8_t rssiMag   = (uint8_t)rssiAbs;
    int8_t  snrClamped = (int8_t)(snr < -128 ? -128 : (snr > 127 ? 127 : snr));

    uint8_t* p = &_forwardBuf[_forwardLen];
    p[0] = LHR_HOP_META_TAG;
    p[1] = LHR_HOP_META_VLEN;
    p[2] = (_deviceId >>  0) & 0xFF;
    p[3] = (_deviceId >>  8) & 0xFF;
    p[4] = (_deviceId >> 16) & 0xFF;
    p[5] = (_deviceId >> 24) & 0xFF;
    p[6] = rssiMag;
    p[7] = (uint8_t)snrClamped;

    _forwardLen += LHR_HOP_META_LEN;
}