/**************************************************************************
 * Library:    Lighthouse Reckoning
 * File:       LHR_Routing.cpp
 * Author:     Fynn Jannis Schulz
 * Co-Design:  Jan Schulz
 * Version:    1.3.0
 * Platform:   Any (Arduino / RP2040 / ESP32)
 * Description:
 *   Packet header construction, neighbor table management, best/second-
 *   best route selection, and routing advertisement (NDAT) triggering.
 *
 * License:    MIT
 **************************************************************************/

#include "LighthouseReckoning.h"


// ================================================================
// Packet Construction — Unencrypted
// ================================================================

void LighthouseReckoning::_buildDataHeader(uint8_t* buf, uint8_t ttl) {
    buf[LHR_DATA_OFFSET_MAGIC]          = LHR_START_BYTE; 
    buf[LHR_DATA_OFFSET_TYPE]           = LHR_PKT_DATA;

    buf[LHR_DATA_OFFSET_SOURCE + 0]     = (_deviceId >> 24) & 0xFF;
    buf[LHR_DATA_OFFSET_SOURCE + 1]     = (_deviceId >> 16) & 0xFF;
    buf[LHR_DATA_OFFSET_SOURCE + 2]     = (_deviceId >> 8 ) & 0xFF;
    buf[LHR_DATA_OFFSET_SOURCE + 3]     = (_deviceId >> 0 ) & 0xFF;

    buf[LHR_DATA_OFFSET_SENDER + 0]     = (_deviceId >> 24) & 0xFF;
    buf[LHR_DATA_OFFSET_SENDER + 1]     = (_deviceId >> 16) & 0xFF;
    buf[LHR_DATA_OFFSET_SENDER + 2]     = (_deviceId >> 8 ) & 0xFF;
    buf[LHR_DATA_OFFSET_SENDER + 3]     = (_deviceId >> 0 ) & 0xFF;

    buf[LHR_DATA_OFFSET_RECEIVER + 0]   = (_bestNeighborId >> 24) & 0xFF;
    buf[LHR_DATA_OFFSET_RECEIVER + 1]   = (_bestNeighborId >> 16) & 0xFF;
    buf[LHR_DATA_OFFSET_RECEIVER + 2]   = (_bestNeighborId >> 8 ) & 0xFF;
    buf[LHR_DATA_OFFSET_RECEIVER + 3]   = (_bestNeighborId >> 0 ) & 0xFF;

    _pendingAckSeqNum = _currentSeqNum;
    buf[LHR_DATA_OFFSET_SEQ_NUM]        = _currentSeqNum++;     // _pendingAckSeqNum records which seq number we expect the DATA_RES
                                                                // to confirm. Post-increment ensures the packet gets the current
                                                                // value while _currentSeqNum is already advanced for the next call.
    buf[LHR_DATA_OFFSET_TTL]            = ttl;
}

void LighthouseReckoning::_buildNDAT(uint8_t* buf) {
    buf[LHR_NDAT_OFFSET_MAGIC]      = LHR_START_BYTE;
    buf[LHR_NDAT_OFFSET_TYPE]       = LHR_PKT_NDAT;
    buf[LHR_NDAT_OFFSET_SENDER + 0] = (_deviceId >> 24) & 0xFF;
    buf[LHR_NDAT_OFFSET_SENDER + 1] = (_deviceId >> 16) & 0xFF;
    buf[LHR_NDAT_OFFSET_SENDER + 2] = (_deviceId >>  8) & 0xFF;
    buf[LHR_NDAT_OFFSET_SENDER + 3] = (_deviceId >>  0) & 0xFF;
    buf[LHR_NDAT_OFFSET_HOPS]       = _hopsToHome;
}

void LighthouseReckoning::_buildDATARES(uint8_t* buf, uint32_t receiverId, uint8_t seqNum) {
    buf[LHR_DATARES_OFFSET_MAGIC] = LHR_START_BYTE;
    buf[LHR_DATARES_OFFSET_TYPE] = LHR_PKT_DATA_RES;

    buf[LHR_DATARES_OFFSET_SENDER + 0]      = (_deviceId  >> 24) & 0xFF;
    buf[LHR_DATARES_OFFSET_SENDER + 1]      = (_deviceId  >> 16) & 0xFF;
    buf[LHR_DATARES_OFFSET_SENDER + 2]      = (_deviceId  >>  8) & 0xFF;
    buf[LHR_DATARES_OFFSET_SENDER + 3]      = (_deviceId  >>  0) & 0xFF;

    buf[LHR_DATARES_OFFSET_RECEIVER + 0]    = (receiverId >> 24) & 0xFF;
    buf[LHR_DATARES_OFFSET_RECEIVER + 1]    = (receiverId >> 16) & 0xFF;
    buf[LHR_DATARES_OFFSET_RECEIVER + 2]    = (receiverId >>  8) & 0xFF;
    buf[LHR_DATARES_OFFSET_RECEIVER + 3]    = (receiverId >>  0) & 0xFF;

    buf[LHR_DATARES_OFFSET_SEQ_NUM] = seqNum;
}


// ================================================================
// Packet Construction — Encrypted
// ================================================================

#if LHR_ENCRYPTION_SUPPORTED

lhr_err_t LighthouseReckoning::_buildEncryptedDataPacket(uint8_t* buf, uint32_t receiverId, uint32_t sourceId, uint8_t ttl, uint8_t seqNum, const uint8_t* payload, size_t len) {
    if (len > LHR_MAX_PAYLOAD_ENC) {
        return LHR_ERR_TOO_LONG;
    }

    uint8_t aad[10];
    aad[0] = LHR_START_BYTE;
    aad[1] = LHR_PKT_DATA;

    aad[2] = (_deviceId >> 24) & 0xFF;
    aad[3] = (_deviceId >> 16) & 0xFF;
    aad[4] = (_deviceId >>  8) & 0xFF;
    aad[5] = (_deviceId >>  0) & 0xFF;

    aad[6] = (receiverId  >> 24) & 0xFF;
    aad[7] = (receiverId  >> 16) & 0xFF;
    aad[8] = (receiverId  >>  8) & 0xFF;
    aad[9] = (receiverId  >>  0) & 0xFF;


    uint8_t plaintext[LHR_DATA_ENC_HEADER_FIELDS_LEN + LHR_MAX_PAYLOAD_ENC];
    // Packet Source Id
    plaintext[0] = (sourceId >> 24) & 0xFF;
    plaintext[1] = (sourceId >> 16) & 0xFF;
    plaintext[2] = (sourceId >>  8) & 0xFF;
    plaintext[3] = (sourceId >>  0) & 0xFF;

    _pendingAckSeqNum = seqNum;
    plaintext[4] = seqNum;

    plaintext[5] = ttl;

    memcpy(&plaintext[LHR_DATA_ENC_HEADER_FIELDS_LEN], payload, len);
    size_t plainLen = LHR_DATA_ENC_HEADER_FIELDS_LEN  + len;

    uint8_t nonce[LHR_NONCE_LEN];
    uint32_t wireCounter = 0;
    lhr_err_t err = _buildNonce(nonce, &wireCounter);
    if (err != LHR_OK) {
        return err;
    }

    uint8_t temp[LHR_DATA_ENC_HEADER_FIELDS_LEN + LHR_MAX_PAYLOAD_ENC];
    uint8_t tag[LHR_MIC_LEN];
    err = _ccmEncrypt(nonce, aad, sizeof(aad), plaintext, plainLen, &temp[0], tag);
    if (err != LHR_OK) {
        return err;
    }

    buf[LHR_DATA_ENC_OFFSET_MAGIC]          = LHR_START_BYTE;
    buf[LHR_DATA_ENC_OFFSET_TYPE]           = LHR_PKT_DATA;

    memcpy(&buf[LHR_DATA_ENC_OFFSET_SOURCE], &temp[0], 4);

    memcpy(&buf[LHR_DATA_ENC_OFFSET_SENDER], &aad[2], 4);

    memcpy(&buf[LHR_DATA_ENC_OFFSET_RECEIVER], &aad[6], 4);

    memcpy(&buf[LHR_DATA_ENC_OFFSET_SEQ_NUM], &temp[4], 1);
    memcpy(&buf[LHR_DATA_ENC_OFFSET_TTL], &temp[5], 1);

    memcpy(&buf[LHR_DATA_ENC_OFFSET_PAYLOAD], &temp[LHR_DATA_ENC_HEADER_FIELDS_LEN], len);


    uint32_t maskedCounter = wireCounter & 0x00FFFFFFUL;
    buf[LHR_DATA_ENC_OFFSET_WIRECOUNTER + 0] = (maskedCounter >> 16) & 0xFF;
    buf[LHR_DATA_ENC_OFFSET_WIRECOUNTER + 1] = (maskedCounter >>  8) & 0xFF;
    buf[LHR_DATA_ENC_OFFSET_WIRECOUNTER + 2] = (maskedCounter >>  0) & 0xFF;

    memcpy(&buf[LHR_DATA_ENC_OFFSET_MIC], tag, LHR_MIC_LEN);

    return LHR_OK;
}

lhr_err_t LighthouseReckoning::_buildEncryptedNDAT(uint8_t* buf) {
    uint8_t aad[6];
    aad[0] = LHR_START_BYTE;
    aad[1] = LHR_PKT_NDAT;
    aad[2] = (_deviceId >> 24) & 0xFF;
    aad[3] = (_deviceId >> 16) & 0xFF;
    aad[4] = (_deviceId >>  8) & 0xFF;
    aad[5] = (_deviceId >>  0) & 0xFF;

    uint8_t plaintext = _hopsToHome;

    uint8_t nonce[LHR_NONCE_LEN];
    uint32_t wireCounter = 0;
    lhr_err_t err = _buildNonce(nonce, &wireCounter);
    if (err != LHR_OK) {
        return err;
    }

    uint8_t tag[LHR_MIC_LEN];
    err = _ccmEncrypt(nonce, aad, sizeof(aad), &plaintext, 1, &buf[LHR_NDAT_ENC_OFFSET_HOPS], tag);
    if (err != LHR_OK) {
        return err;
    }

    buf[LHR_NDAT_ENC_OFFSET_MAGIC] = LHR_START_BYTE;
    buf[LHR_NDAT_ENC_OFFSET_TYPE]  = LHR_PKT_NDAT;
    memcpy(&buf[LHR_NDAT_ENC_OFFSET_SENDER], &aad[2], 4);

    uint32_t maskedCounter = wireCounter & 0x00FFFFFFUL;
    buf[LHR_NDAT_ENC_OFFSET_WIRECOUNTER + 0] = (maskedCounter >> 16) & 0xFF;
    buf[LHR_NDAT_ENC_OFFSET_WIRECOUNTER + 1] = (maskedCounter >>  8) & 0xFF;
    buf[LHR_NDAT_ENC_OFFSET_WIRECOUNTER + 2] = (maskedCounter >>  0) & 0xFF;

    memcpy(&buf[LHR_NDAT_ENC_OFFSET_MIC], tag, LHR_MIC_LEN);

    return LHR_OK;
}

lhr_err_t LighthouseReckoning::_buildEncryptedRFCN(uint8_t* buf) {
    uint8_t aad[6];
    aad[0] = LHR_START_BYTE;
    aad[1] = LHR_PKT_RFCN;
    aad[2] = (_deviceId >> 24) & 0xFF;
    aad[3] = (_deviceId >> 16) & 0xFF;
    aad[4] = (_deviceId >>  8) & 0xFF;
    aad[5] = (_deviceId >>  0) & 0xFF;

    uint8_t nonce[LHR_NONCE_LEN];
    uint32_t wireCounter = 0;
    lhr_err_t err = _buildNonce(nonce, &wireCounter);
    if (err != LHR_OK) {
        return err;
    }

    uint8_t tag[LHR_MIC_LEN];
    err = _ccmEncrypt(nonce, aad, sizeof(aad), nullptr, 0, nullptr, tag);
    if (err != LHR_OK) {
        return err;
    }

    buf[LHR_RFCN_ENC_OFFSET_MAGIC] = LHR_START_BYTE;
    buf[LHR_RFCN_ENC_OFFSET_TYPE]  = LHR_PKT_RFCN;
    memcpy(&buf[LHR_RFCN_ENC_OFFSET_SENDER], &aad[2], 4);

    uint32_t maskedCounter = wireCounter & 0x00FFFFFFUL;
    buf[LHR_RFCN_ENC_OFFSET_WIRECOUNTER + 0] = (maskedCounter >> 16) & 0xFF;
    buf[LHR_RFCN_ENC_OFFSET_WIRECOUNTER + 1] = (maskedCounter >>  8) & 0xFF;
    buf[LHR_RFCN_ENC_OFFSET_WIRECOUNTER + 2] = (maskedCounter >>  0) & 0xFF;

    memcpy(&buf[LHR_RFCN_ENC_OFFSET_MIC], tag, LHR_MIC_LEN);

    return LHR_OK;
}

lhr_err_t LighthouseReckoning::_buildEncryptedDATARES(uint8_t* buf, uint32_t receiverId, uint8_t seqNum) {
    uint8_t aad[10];
    aad[0] = LHR_START_BYTE;
    aad[1] = LHR_PKT_DATA_RES;
    aad[2] = (_deviceId  >> 24) & 0xFF;
    aad[3] = (_deviceId  >> 16) & 0xFF;
    aad[4] = (_deviceId  >>  8) & 0xFF;
    aad[5] = (_deviceId  >>  0) & 0xFF;
    aad[6] = (receiverId >> 24) & 0xFF;
    aad[7] = (receiverId >> 16) & 0xFF;
    aad[8] = (receiverId >>  8) & 0xFF;
    aad[9] = (receiverId >>  0) & 0xFF;

    uint8_t plaintext = seqNum;

    uint8_t nonce[LHR_NONCE_LEN];
    uint32_t wireCounter = 0;
    lhr_err_t err = _buildNonce(nonce, &wireCounter);
    if (err != LHR_OK) {
        return err;
    }

    uint8_t tag[LHR_MIC_LEN];
    err = _ccmEncrypt(nonce, aad, sizeof(aad), &plaintext, 1, &buf[LHR_DATARES_ENC_OFFSET_SEQ_NUM], tag);
    if (err != LHR_OK) {
        return err;
    }

    buf[LHR_DATARES_ENC_OFFSET_MAGIC] = LHR_START_BYTE;
    buf[LHR_DATARES_ENC_OFFSET_TYPE]  = LHR_PKT_DATA_RES;
    memcpy(&buf[LHR_DATARES_ENC_OFFSET_SENDER],   &aad[2], 4);
    memcpy(&buf[LHR_DATARES_ENC_OFFSET_RECEIVER], &aad[6], 4);

    uint32_t maskedCounter = wireCounter & 0x00FFFFFFUL;
    buf[LHR_DATARES_ENC_OFFSET_WIRECOUNTER + 0] = (maskedCounter >> 16) & 0xFF;
    buf[LHR_DATARES_ENC_OFFSET_WIRECOUNTER + 1] = (maskedCounter >>  8) & 0xFF;
    buf[LHR_DATARES_ENC_OFFSET_WIRECOUNTER + 2] = (maskedCounter >>  0) & 0xFF;

    memcpy(&buf[LHR_DATARES_ENC_OFFSET_MIC], tag, LHR_MIC_LEN);

    return LHR_OK;
}

#endif // LHR_ENCRYPTION_SUPPORTED

// ================================================================
// Forward / Retry Buffer Management
// ================================================================

void LighthouseReckoning::_storeForwardPacket(uint8_t* buf, size_t len) {
    // buf typically lives on the caller's stack (e.g. sendData()'s local
    // array) and would go out of scope before resends/retries happen.
    // Copying into the persistent _forwardBuf member keeps the packet
    // alive across the full retry state machine in _confirmDataRes().
    memcpy(_forwardBuf, buf, len);
    _forwardLen = len;
}


// ================================================================
// Neighbor Table Management
// ================================================================

int LighthouseReckoning::_findNeighbor(uint32_t Id) {
    for (int i = 0; i < _neighborCount; i++) {
        if (_neighbors[i].Id == Id) {
            return i;
        }
    }
    return -1;
}

bool LighthouseReckoning::_isAdmissibleNeighbor(uint8_t hops) const {
    if ((int)hops + 1 >= LHR_HOPS_NO_ROUTE) return false;   // would make us 255 = "no route"
    if (_hopsToHome == LHR_HOPS_NO_ROUTE) {
        // We still owe our neighbours the 255 for the route we just lost. Until it is sent,
        // only take a neighbour with at most our OLD hops: whatever routes through us advertises
        // more, so this never admits a child (a sibling at equal hops is fine).
        if (_ndatPending && _lastAdvertisedHops != LHR_HOPS_NO_ROUTE) return hops <= _lastAdvertisedHops;
        
        // After the 255 was sent, keep rejecting stale downstream routes during the hold-down period.
        if (_holdDownActive && (long)(_holdDownUntilMs - LHR_MILLIS()) > 0) return hops <= _holdDownHops;
        return true;                                        // no route yet: take any valid neighbour
    }
    return hops < _hopsToHome;                              // otherwise only strictly closer than us
}

static bool linkValueValid(float v) {
    return v > -200.0f && v < 100.0f;       // false for NaN and the UNKNOWN sentinels
}

static float smoothLinkValue(float oldValue, float sample) {
    if (!linkValueValid(sample)) return oldValue;
    if (!linkValueValid(oldValue)) return sample;
    return oldValue + (sample - oldValue) / LHR_LINK_SMOOTHING_DIV;
}

lhr_err_t LighthouseReckoning::_updateNeighbor(uint32_t Id, uint8_t hops, float rssi, float snr) {
    if (hops < _minimumAcceptedHops) {
        LHR_DEBUG_PRINTLN("[ROUTE] minimumAcceptedHops: rejecting 0x%08lX (hops=%d < min=%d)", (unsigned long)Id, hops, _minimumAcceptedHops);
        return LHR_OK;
    }
    int index = _findNeighbor(Id);

    if (index < 0 && !_isAdmissibleNeighbor(hops)) {
        LHR_DEBUG_PRINTLN("[ROUTE] Not admitting 0x%08lX (hops=%d, own=%d)", (unsigned long)Id, hops, _hopsToHome);
        return LHR_OK;
    }

    if (index >= 0) {
        _neighbors[index].hops_to_home = hops;
        _neighbors[index].rssi         = rssi;
        _neighbors[index].rssi_avg     = smoothLinkValue(_neighbors[index].rssi_avg, rssi);
        _neighbors[index].snr_avg      = smoothLinkValue(_neighbors[index].snr_avg, snr);
        _neighbors[index].last_seen_ms = LHR_MILLIS();
        LHR_DEBUG_PRINTLN("[ROUTE] Updated neighbor 0x%08lX hops=%d rssi=%.1f snr=%.1f", (unsigned long)Id, hops, rssi, snr);
    }
    else if (_neighborCount >= LHR_MAX_NEIGHBORS) {
        // Table full — find the current worst entry
        int worstIdx = 0;
        for (int i = 1; i < _neighborCount; i++) {
            bool worse = (_neighbors[i].hops_to_home > _neighbors[worstIdx].hops_to_home) ||
                         (_neighbors[i].hops_to_home == _neighbors[worstIdx].hops_to_home &&
                          _neighbors[i].rssi < _neighbors[worstIdx].rssi);
            if (worse) worstIdx = i;
        }

        bool newIsBetter = (hops < _neighbors[worstIdx].hops_to_home) ||
                           (hops == _neighbors[worstIdx].hops_to_home &&
                            rssi > _neighbors[worstIdx].rssi);

        if (!newIsBetter) {
            LHR_DEBUG_PRINTLN("[ROUTE] Table full, 0x%08lX not better than worst, dropping", (unsigned long)Id);
            return LHR_ERR_FULL_NEIGHBORS;
        }

        LHR_DEBUG_PRINTLN("[ROUTE] Evicting 0x%08lX for 0x%08lX", (unsigned long)_neighbors[worstIdx].Id, (unsigned long)Id);
        _neighbors[worstIdx].Id           = Id;
        _neighbors[worstIdx].hops_to_home = hops;
        _neighbors[worstIdx].acks_sent     = 0;
        _neighbors[worstIdx].acks_received = 0;
        _neighbors[worstIdx].rssi         = rssi;
        _neighbors[worstIdx].rssi_avg     = smoothLinkValue(LHR_RSSI_UNKNOWN, rssi);
        _neighbors[worstIdx].snr_avg      = smoothLinkValue(LHR_SNR_UNKNOWN, snr);
        _neighbors[worstIdx].last_seen_ms = LHR_MILLIS();
    }
    else {
        _neighbors[_neighborCount].Id           = Id;
        _neighbors[_neighborCount].hops_to_home = hops;
        _neighbors[_neighborCount].acks_sent     = 0;
        _neighbors[_neighborCount].acks_received = 0;
        _neighbors[_neighborCount].rssi         = rssi;
        _neighbors[_neighborCount].rssi_avg     = smoothLinkValue(LHR_RSSI_UNKNOWN, rssi);
        _neighbors[_neighborCount].snr_avg      = smoothLinkValue(LHR_SNR_UNKNOWN, snr);
        _neighbors[_neighborCount].last_seen_ms = LHR_MILLIS();
        LHR_DEBUG_PRINTLN("[ROUTE] New neighbor added 0x%08lX hops=%d rssi=%.1f snr=%.1f", (unsigned long)Id, hops, rssi, snr);
        _neighborCount++;
    }

    _recomputeRoute();
    return LHR_OK;
}

bool LighthouseReckoning::_removeNeighbor(uint32_t Id) {
    int index = _findNeighbor(Id);
    if (index < 0) {
        return false;
    }
    _neighbors[index] = _neighbors[_neighborCount - 1];     // swap-remove, same as in _pruneStaleNeighbors()
    _neighborCount--;
    return true;
}

// Counts one DATA transmission towards a neighbor. A resend after a lost DATA_RES counts again,
// so acks_received / acks_sent measures the round trip DATA + DATA_RES.
void LighthouseReckoning::_noteDataSent(uint32_t receiverId) {
    int index = _findNeighbor(receiverId);
    if (index < 0) return;
    lhr_neighbor_t& n = _neighbors[index];
    if (n.acks_sent >= LHR_LINK_ACK_WINDOW) {
        n.acks_sent     /= 2;
        n.acks_received /= 2;
    }
    n.acks_sent++;
}

// Credits the neighbor that actually sent the confirming DATA_RES.
void LighthouseReckoning::_noteDataAcked(uint32_t senderId) {
    int index = _findNeighbor(senderId);
    if (index < 0) return;
    lhr_neighbor_t& n = _neighbors[index];
    if (n.acks_received < n.acks_sent) {
        n.acks_received++;
    }
}

void LighthouseReckoning::_pruneStaleNeighbors() {
    unsigned long now = LHR_MILLIS();
    unsigned long timeout = (unsigned long)_beaconIntervalMs * LHR_NEIGHBOR_TIMEOUT_BEACONS;
    bool removed = false;

    for (int i = 0; i < _neighborCount; i++) {
        if (now - _neighbors[i].last_seen_ms >= timeout) {
            LHR_DEBUG_PRINTLN("[ROUTE] Neighbor 0x%08lX timed out, removing", (unsigned long)_neighbors[i].Id);
            _neighbors[i] = _neighbors[_neighborCount - 1];  // swap-remove
            _neighborCount--;
            i--;                        // Re-check this index because the last entry was moved into this position.
            removed = true;
        }
    }

    if (removed) {
        _recomputeRoute();
    }
}

void LighthouseReckoning::_resetNeighborTable() {
    // Clearing fields here is defensive only — _neighborCount = 0 below
    // already makes all entries logically invalid/unreachable. Helps
    // avoid confusion when inspecting raw memory during debugging.
    for(int i = 0; i < _neighborCount; i++) {
        _neighbors[i].Id             = 0;
        _neighbors[i].hops_to_home   = LHR_HOPS_NO_ROUTE;
        _neighbors[i].rssi           = LHR_RSSI_UNKNOWN;
        _neighbors[i].rssi_avg       = LHR_RSSI_UNKNOWN;
        _neighbors[i].snr_avg        = LHR_SNR_UNKNOWN;
        _neighbors[i].acks_sent      = 0;
        _neighbors[i].acks_received  = 0;
    }
    _neighborCount = 0;
    _hopsToHome = LHR_HOPS_NO_ROUTE;
    _bestNeighborId = 0;
    _secondBestNeighborId = 0;
}


// ================================================================
// Routing Selection
// ================================================================

int LighthouseReckoning::_findBestNeighbor() {

    // Candidates must be strictly closer to home than we were until now.
    // A neighbour whose hops rose to our level or above can no longer be a
    // valid parent (it may be routing through us), so it is skipped here.
    const uint8_t ref = _hopsToHome;

    int bestIdx   = -1;
    int secondIdx = -1;

    auto isValidParent = [this, ref](int i) -> bool {
        if ((int)_neighbors[i].hops_to_home + 1 >= LHR_HOPS_NO_ROUTE) {
            return false;
        }
        // Not strictly closer than we were: not a valid parent.
        return ref == LHR_HOPS_NO_ROUTE || _neighbors[i].hops_to_home < ref;
    };

    auto isBetter = [this](int a, int b) -> bool {
        if (_neighbors[a].hops_to_home != _neighbors[b].hops_to_home) {
            return _neighbors[a].hops_to_home < _neighbors[b].hops_to_home;
        }

        return _neighbors[a].rssi > _neighbors[b].rssi;
    };

    // Single-pass selection of best and second-best neighbor (by hop count,
    // then RSSI as tiebreaker). Whenever a new best is found, the previous
    // best is "demoted" to second-best candidate (but only if it's actually
    // better than the current second-best) — this avoids a second loop over
    // the neighbor table just to find the runner-up.
    for (int i = 0; i < _neighborCount; i++) {

        if (!isValidParent(i)) {
            continue;
        }

        if (bestIdx == -1) {
            bestIdx = i;
        }
        else if (isBetter(i, bestIdx)) {
            if (secondIdx == -1 || isBetter(bestIdx, secondIdx)) {
                secondIdx = bestIdx;
            }

            bestIdx = i;
        }
        else if (secondIdx == -1 || isBetter(i, secondIdx)) {
            secondIdx = i;
        }
    }

    if (bestIdx == -1) {
        _bestNeighborId       = 0;
        _secondBestNeighborId = 0;
        _hopsToHome           = LHR_HOPS_NO_ROUTE;
        return -1;
    }

    _bestNeighborId       = _neighbors[bestIdx].Id;
    _hopsToHome           = _neighbors[bestIdx].hops_to_home + 1;       // _hopsToHome = min(_neighbors[bestIdx].hops_to_home + 1, (int)LHR_HOPS_NO_ROUTE - 1); maybe later

    if (secondIdx != -1 && _neighbors[secondIdx].hops_to_home >= _hopsToHome) {
        secondIdx = -1;     // second best must be strictly closer than we are
    }

    // Falls back to bestNeighborId when there's no distinct second-best
    // (e.g. only one neighbor known). This mirrors the special-case
    // handling in _forwardDataPacket()'s loop-avoidance logic.
    _secondBestNeighborId = (secondIdx != -1)
                            ? _neighbors[secondIdx].Id
                            : _bestNeighborId;

    LHR_DEBUG_PRINTLN("[ROUTE] Best: 0x%08lX hops=%d rssi=%.1f",
        (unsigned long)_bestNeighborId, _hopsToHome, _neighbors[bestIdx].rssi);
    LHR_DEBUG_PRINTLN("[ROUTE] Second best: 0x%08lX hops=%d rssi=%.1f",
        (unsigned long)_secondBestNeighborId,
        secondIdx != -1 ? _neighbors[secondIdx].hops_to_home + 1 : _hopsToHome,
        secondIdx != -1 ? _neighbors[secondIdx].rssi : _neighbors[bestIdx].rssi);


    return bestIdx;
}

// Re-selects the route after the neighbor table changed and advertises it if needed.
void LighthouseReckoning::_recomputeRoute() {
    int best = _findBestNeighbor();
    if (best < 0 && _neighborCount > 0) {
        _resetNeighborTable();      // no valid parent left: also drop the stale entries
    }
    _sendNdatIfNeeded();
}


// ================================================================
// Debug Utilities
// ================================================================

void LighthouseReckoning::printNeighborTable() {
#ifdef LHR_DEBUG
    LockGuard guard(_lock);
    // Debug-only utility for manual inspection during development.
    // Compiled out entirely unless LHR_DEBUG is defined — no runtime cost in release builds.
    int best = _findNeighbor(_bestNeighborId);

    LHR_DEBUG_PRINTLN("---- Neighbor Table ----");
    for (int i = 0; i < _neighborCount; i++) {
        LHR_DEBUG_PRINTLN("%d: ID=0x%08lX | Hops=%d | RSSI=%.1f (avg %.1f) | SNR avg=%.1f | ACK=%u/%u%s",
            i, (unsigned long)_neighbors[i].Id, _neighbors[i].hops_to_home, _neighbors[i].rssi,
            _neighbors[i].rssi_avg, _neighbors[i].snr_avg,
            (unsigned)_neighbors[i].acks_received, (unsigned)_neighbors[i].acks_sent,
            (i == best) ? "  <-- BEST" : "");
    }
    LHR_DEBUG_PRINTLN("My hops to home = %d", _hopsToHome);
    LHR_DEBUG_PRINTLN("Best: 0x%08lX  Second best: 0x%08lX", (unsigned long)_bestNeighborId, (unsigned long)_secondBestNeighborId);
    LHR_DEBUG_PRINTLN("------------------------");
#endif
}


// ================================================================
// Routing Advertisements
// ================================================================

void LighthouseReckoning::_sendNdatIfNeeded() {
    if (_role != LHR_ROLE_NODE) return;                                             // Home nodes always have a fixed hopsToHome value of 0 and can't change
    if (_hopsToHome == _lastAdvertisedHops) return;                                 // Only advertise when the route changed.
    unsigned long now = LHR_MILLIS();
    if (now - _lastTriggeredNdatMs < _minTriggeredUpdateGapMs) {           // Limit triggered NDAT updates to avoid unnecessary airtime usage.
        // ...but never swallow the 255 for a lost route: nobody calls us again, so schedule it for after the gap.
        if (_hopsToHome == LHR_HOPS_NO_ROUTE && !_ndatPending) {
            _sendNDAT();
            _ndatJitterMs += _minTriggeredUpdateGapMs - (now - _lastTriggeredNdatMs);
        }
        return;
    }
    if (_waitingForDataRes && _hopsToHome != LHR_HOPS_NO_ROUTE) return;             // Do not interfere with an active DATA retry cycle (except for the route-lost advertisement).

    _sendNDAT();
}
