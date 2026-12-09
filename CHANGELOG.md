# Changelog

All notable changes to this project will be documented in this file.

## [1.4.0] - 2026-12-09

### Added

* Replay protection for encrypted packets: after the MIC check, the Nonce Counter of a received packet must be greater than the last one accepted from the same sender, otherwise the packet is dropped (`LHR_ERR_REPLAY`, visible in debug output only). Enabled by default; `setReplayProtection()` switches it, `getReplayRejectCount()` returns the number of rejected packets.
* Per-neighbor link diagnostics (smoothed RSSI and SNR, DATA/DATA_RES round-trip counters), shown by `printNeighborTable()`. They do not influence routing.
* nRF52 (Adafruit-based cores) support for encryption: nonce counter storage on InternalFS (`/lhr_nonce.bin`).
* `LHR_DISABLE_OWN_DATA_BUFFER` can be defined in the build flags.

### Changed

* **API:** `LHR_UPDATE_TX_RESEND` is renamed to `LHR_UPDATE_TX_STARTED` and `LHR_UPDATE_TX_BEACON_SEND` to `LHR_UPDATE_TX_BEACON_HANDLED` (values unchanged). `LHR_UPDATE_TX_STARTED` covers every transmission started by the retry state machine, `LHR_UPDATE_TX_BEACON_HANDLED` a handled periodic beacon even if nothing went on air.
* `sendData()` takes `const uint8_t*`.
* The buffer passed to the `onDataReceived()` callback is the receive buffer itself and is valid only during the call.
* Routing and retry behavior (no change to any packet layout): a relay without a route refuses a DATA packet with an NDAT advertising hop count 255 instead of confirming it; the RFCN of a retry cycle no longer clears the neighbor table, the next hop is judged after the RFCN wait; after a lost route a hold-down window (2 x resend delay) limits which neighbors are admitted, then an RFCN is sent; a Node never holds a hop count above 254. See `docs/PROTOCOL_REFERENCE.md` sections 2.3, 2.4, 4 and 5.
* In Encrypted Mode a DATA packet addressed to another Node is discarded before decryption (the Receiver ID is AAD).
* `LHR_RamConfig.h`: the own-data buffer is disabled with `LHR_DISABLE_OWN_DATA_BUFFER` (build flag or file).
* The debug line `[UPDATE] TX in progress`, printed on every loop iteration during a transmission, was removed.
* Removed unused critical-section macros.
* The build fails with an error on platforms that define `LHR_ENCRYPTION_SUPPORTED` but have no nonce storage backend.

### Fixed

* An encrypted DATA_RES or refusal NDAT that could not be built left the radio without receive mode until the next transmission.
* The hop-metadata space check used the unencrypted limit in Encrypted Mode.
* A neighbor at hop count 254 could be selected as parent and led to an inconsistent route state.
* nRF52 and ESP32: an unreadable nonce counter made the counter restart silently at 0. `enableEncryption(true)` now fails with `LHR_ERR_STORE_READ_FAIL`.
* NDAT packets with sender ID 0 or the Node's own ID no longer create neighbor entries.
* Debug output: corrected hex dump padding; `%u`/`%08lX` with explicit casts for portable printf on 16-bit and 32-bit targets.
* `LHR_Packet.h` includes `LHR_TypeDef.h` (it uses `LHR_MIC_LEN`).

### Known Limitations

* The sequence number starts at 0 again after a restart; the duplicate cache holds 8 entries and has no time component.
* A lost or unreadable nonce counter cannot be detected on RP2040 (an erased EEPROM area reads as "no counter stored"). On nRF52, recovering from `LHR_ERR_STORE_READ_FAIL` requires deleting the nonce file, which restarts the counter.
* The duty-cycle window is a fixed period, not a sliding window.
* A DATA packet that arrives while the Node waits for its own DATA_RES is dropped without a reply. A neighbor that is itself waiting sends no NDAT and can be judged silent.
* The relay device ID in the experimental hop metadata is little-endian, unlike all other IDs.

## [1.3.0] - 2026-10-16

### Added

* `getNextUpdateInMs()` for power-aware scheduling: returns how long the application may wait before `update()` must be called again (0 if immediately). DIO1 interrupts still wake the node early for incoming packets. See the `SleepyNode` examples for ESP32 and RP2040.
* Single-slot queue for locally originated data: while a forwarding or retry cycle is active, one `sendData()` call is queued and sent once the cycle ends, instead of returning `LHR_ERR_BUSY`. A second call while the slot is occupied still returns `LHR_ERR_BUSY`. Only locally originated data is queued; relayed packets are not affected.
* Compile-time RAM toggles in `LHR_RamConfig.h`. Currently one toggle: `LHR_ENABLE_OWN_DATA_BUFFER` (enabled by default, ~248 bytes RAM; disable on RAM-constrained boards).
* `SleepyNode` examples for ESP32 and RP2040.
* `espidf` listed as supported framework in `library.json`.

### Changed

* `isBusy()` returns `true` only when a transmission is in progress, or when a forward cycle is active and the own-data slot is occupied (with the toggle enabled). Behavior without the toggle is unchanged.
* `sendData()` documentation updated to describe the queuing behavior.

### Fixed

* ESP32 encryption support is now detected via `ESP_PLATFORM` in addition to the existing macros.

### Known Limitations

* The own-data queue holds exactly one packet. Multiple pending packets are intentionally not supported; relayed packets are not queued, to avoid head-of-line blocking and unnecessary RAM use in the mesh.
* Retry tracking is still global (one retry cycle at a time), not per packet.

## [1.2.0] - 2026-09-22

### Added

* Cross-core (dual-core) safety for RP2040 and ESP32: public API functions (`beginAsHome()`, `beginAsNode()`, `sendData()`, `update()`, `isBusy()`, duty-cycle getters/setters, encryption functions) and select internal/debug functions (`printNeighborTable()`) are now guarded by an internal recursive lock.

### Changed

* Updated file headers and protocol/version references to v1.2.0.
* README now references the general Zenodo DOI instead of a version-specific one.

### Fixed

* Fixed unused-parameter compiler warnings in `_handleNDAT()` and `_handleRFCN()` on MCUs without encryption support.

## [1.1.0] - 2026-09-11

### Added

* Optional AES-128-CCM encryption and authentication for all packet types: `DATA`, `NDAT`, `RFCN`, and `DATA_RES`.
* Persistent nonce counter storage with crash-safe counter reservation on ESP32 and RP2040.
* Encryption-related public API: `setEncryptionKey()`, `enableEncryption()`, and `isEncryptionEnabled()`.
* New error codes for encryption, authentication, nonce, and persistent storage failures.
* Protocol documentation for encrypted packet formats, nonce handling, encryption mode, and security considerations.

### Changed

* Encrypted DATA packets now use a larger packet header, and maximum payload size and duty-cycle airtime calculations account for the additional encryption overhead.
* Relayed encrypted DATA packets are decrypted and authenticated before forwarding and re-encrypted with a new nonce.
* Updated protocol version and API documentation to reflect the v1.1.0 encryption features.

### Known Limitations

* Encryption is currently supported only on ESP32 and RP2040.
* Every node in a given mesh must use the same encryption key. Nodes with encryption enabled and nodes without encryption enabled cannot interoperate.
* Replay protection is not currently implemented.
* Encryption is hop-by-hop rather than end-to-end; relaying nodes decrypt and re-encrypt packets before forwarding them.

## [1.0.0] - 2026-08-11

Initial public release of Lighthouse Reckoning.
Development started in late June 2026; this repository was made public in August 2026.

### Added

#### Core Protocol

* Single-sink LoRa mesh networking with one Home node and multiple Sensor/Relay nodes.
* Distance-vector routing based on hop count and RSSI.
* Four packet types: `DATA`, `NDAT`, `RFCN`, and `DATA_RES`.
* Hop-by-hop delivery confirmation using `DATA_RES`.
* Neighbor discovery and route advertisement.
* Reactive route discovery and recovery using `RFCN`.
* Duplicate packet detection.
* Loop avoidance during packet forwarding.
* Configurable TTL for DATA packets.

#### Reliability

* Configurable DATA retry handling with timeout and route recovery.
* Maximum local retry limit.
* TX watchdog for recovery from stalled transmissions.
* Non-blocking packet processing through `update()`.

#### Duty Cycle

* Optional duty-cycle management.
* Percentage-based and absolute airtime limits.
* Configurable duty-cycle window and airtime budget.
* Radio airtime accounting based on RadioLib's time-on-air calculation.

#### Radio / Transport

* RadioLib-based radio abstraction using `PhysicalLayer`.
* SX126x validation, including SX1262.
* Channel Activity Detection (CAD) before transmission.
* Randomized jitter for NDAT responses to reduce collisions.
* Interrupt-driven radio event handling.

#### Public API

* `beginAsHome()` and `beginAsNode()` for node initialization.
* `sendData()` for application data transmission.
* `update()` and `handleDio1Rise()` for non-blocking operation.
* Configuration for TTL, retries, beacon timing, watchdog timeout, and duty cycle.
* Status and routing information getters.
* `onDataReceived()` callback for received application data.
* Radio error reporting through `getLastRadioError()`.

#### Debug Utilities

* Minimum-hop-distance filtering for multi-hop testing.
* Optional per-hop routing metadata (experimental — not part of the stable wire format).
* Neighbor table inspection and debug output.

#### Platform Support

* Raspberry Pi Pico 2 / RP2040.
* ESP32.
* Platform abstraction for timing and critical sections.
* Generic Arduino and additional platform support where compatible.

#### Examples

* `HomeNode` — Home node and data reception.
* `BasicNode` — Basic Sensor/Relay node.
* `RelayNode` — Relay configuration.
* `NodeAckTracking` — Monitoring hop confirmations.
* `NodeConfiguration` — Library configuration.

#### Documentation

* `docs/PROTOCOL.md` — normative protocol specification.
* `docs/PROTOCOL_REFERENCE.md` — protocol specification with implementation references.
* `README.md` — project overview, installation, usage, and configuration.

### Known Limitations

* No encryption or authentication.
* `DATA_RES` provides hop-by-hop confirmation only; it does not provide end-to-end confirmation that a packet reached Home.
* A relay processes only one forwarded DATA packet at a time and does not queue additional packets.
* Routing metadata is experimental and is not part of the stable wire protocol.
