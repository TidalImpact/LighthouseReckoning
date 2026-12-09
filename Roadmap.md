# Lighthouse Reckoning — Roadmap

## Ongoing — Runs alongside every release

- Hardware testing across STM32 and other supported boards
- Chip evaluation and compatibility testing for other LoRa chips
- Stability, long-running and field tests
- Keep documentation and debug logging up to date

---

## v1.1 — Security

- AES-128-CCM
- PSK / key handling
- Authentication / integrity
- Nonce management

---

## v1.2 — Dual-Core Safety

- Shared-state protection
- Atomics / locks / critical sections

---

## v1.3 — Data Queue

- Data packet queuing
- Multiple pending packets
- Retry tracking per packet
- **Sleep mode:** allow the node to tell the caller how long it can safely remain asleep before it needs to wake up and call `update()` again

---

## v1.4 — Link Diagnostics & Replay Protection

- Per-neighbour link diagnostics (smoothed RSSI/SNR, DATA round-trip counters), collected for diagnostics only
- Retry and route-loss handling (next-hop judgement, hold-down)
- Replay protection for encrypted packets
- nRF52 encryption storage backend

Not part of 1.4 (moved to the 2.x series): split routing/incoming neighbour
tables, weighted neighbour score (hops, SNR, RSSI), retry reliability as a
routing input.

---

## v1.5 — Wire Abstraction

- Separate the packet format from the routing logic, so that a future
  protocol version only replaces the packet layer
- No change on the air: packets stay byte-identical to 1.4

---

## v2.0 — New Wire Protocol

- New packet format

---

## v2.1 — Learning: Timing

- Per-neighbour timestamp logging
- Interval estimation
- Early **"free window" estimation**
  - Identify periods where the LoRa chip does not need to be active
  - Primarily collect this information as groundwork for future SF/BW switching
  - Potentially use the information later to reduce LoRa power consumption

---

## v2.2 — Experimental: Mobility Detection

- Detect whether a node is stationary or moving
- RSSI/SNR trends
- Link stability
- Neighbour churn
- Stationary / transitioning / mobile states
- Confidence / hysteresis

---

## v2.3 — Experimental: Link Behaviour

- Track how link quality changes over time
- Identify stable vs. unstable links
- Track how quickly link quality changes
- Correlate link behaviour with retries and observed RSSI/SNR
- Build a better understanding of individual link behaviour

---

## v2.4 — Experimental: Spreading Factor (SF) / Bandwidth (BW) Suitability

- Learn which **SF/BW combinations** are likely to work for each link without actually switching them
- Compare lower SF/BW combinations for:
  - Shorter airtime
  - Higher data rate
- Compare higher SF/BW combinations for:
  - Increased robustness
  - Better reliability
- Learn the trade-off between reliability, airtime and data rate
- Use RSSI/SNR, retry history and observed link behaviour as inputs
- Try to find an efficient way to **guess or calculate a good SF/BW combination**
- Pure data collection to prepare for Multi-SF/Multi-BW

---

## v2.5 — Advanced Routing

- Weighted neighbour score and split neighbour tables (moved from 1.4)
- Multi-SF / Multi-BW
- SF/BW fallback and negotiation
- Failure detection
- Load balancing
- Load as a routing-score factor
- Route avoidance for overloaded/unreliable relays
- Advanced routing using learned data:
  - Neighbour reliability
  - Timing / intervals
  - Free windows
  - Mobility
  - SF/BW suitability
  - Predicted neighbour behaviour