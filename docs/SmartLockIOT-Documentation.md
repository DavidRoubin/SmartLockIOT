# SmartLock IoT Node — Software Documentation

> Source‑of‑truth document for the firmware running on the **SmartLock IoT node**
> (STM32L412 + MFRC522 + Seeed LoRa‑E5 + servo). Structured for import into
> uuDocument as four chapter pages.

---

## 1. Software Solution

### 1.1 Purpose

The node is the *door‑side* half of a two‑device access‑control system. It reads
RFID cards presented by users, asks the gateway over a LoRa P2P link whether
the card is allowed in, and — on `granted` — drives a servo to physically
release the lock. Every tap and every outcome is reported to the gateway so
that the backend can keep a complete audit trail and run analytics on space
occupancy.

In the language of the business case:
- Replaces lost / copied physical keys with revocable RFID credentials.
- Provides real‑time per‑door authorization decisions.
- Logs every entry / denial event with a UTC timestamp.
- Adds value at low BOM cost (≈ 400 Kč per door).

### 1.2 Hardware platform

| Function | Component | Interface |
|---|---|---|
| MCU | **STM32L412KBUx** (Cortex‑M4F, 80 MHz, 128 KB flash, 40 KB RAM) | — |
| RFID reader | **NXP MFRC522** | SPI1 8‑bit @ 5 MHz, mode 0 |
| Wireless | **Seeed LoRa‑E5 mini** | USART1 @ 115 200 8N1, AT command set, **LoRa P2P** (`AT+MODE=TEST`) |
| Actuator | Hobby servo (SG90 class) | TIM2 CH1 PWM, 50 Hz, 1 µs resolution |
| User feedback | Green LED `LD3` | GPIO PB3 |
| Time | On‑chip RTC | LSE 32.768 kHz |
| Reliability | On‑chip IWDG | LSI ÷ 64, ~8 s timeout |

Pin labels (`MFRC_CS`, `MFRC_RST`, `LORA_RST`, `PWM_OUT`, `LD3`) are defined in
`SmartLockIOT.ioc` and exposed as macros via `main.h`.

### 1.3 Software platform

- **STM32 HAL** (CubeMX‑generated) for peripheral drivers.
- **FreeRTOS** via the **CMSIS‑OS v2** wrapper (`cmsis_os.h`).
- **Newlib reentrant** locking glue for thread‑safe `malloc` / `printf` / `errno`.
- Application code in plain C11, no dynamic allocation outside FreeRTOS heap.

### 1.4 Boundaries

The node deliberately does **not**:
- Maintain its own allow‑list of cards. Every decision is taken by the gateway.
- Persist logs across power loss. If the gateway is unreachable, queued events
  are lost on reset. (Future: NVRAM ring buffer.)
- Authenticate the LoRa link. P2P frames are CRC‑checked but not signed; an
  attacker on the same RF settings can spoof. **Adding an HMAC over the payload
  is the recommended next iteration.**
- Speak LoRaWAN. The Seeed module is intentionally configured in `MODE=TEST`
  for raw P2P, not joined to a network server.

---

## 2. Architecture

### 2.1 Component hierarchy (uuBML)

This component tree maps 1:1 onto a uuBML component diagram. Indentation =
containment; arrows = data‑flow / dependency.

```
SmartLockNode                                       [System]
├─ Hardware                                         [Subsystem]
│  ├─ STM32L412KBUx                                 [Block]
│  ├─ MFRC522                                       [Block]
│  ├─ Servo                                         [Block]
│  ├─ LoRa-E5 mini                                  [Block]
│  └─ LD3 LED                                       [Block]
│
└─ Firmware                                         [Subsystem]
   ├─ ApplicationLayer                              [Component]
   │  ├─ app                                        [Module]    — task bodies, queues, state machine
   │  ├─ protocol                                   [Module]    — wire format, CRC, hex codec
   │  ├─ rtc_util                                   [Module]    — epoch ↔ RTC
   │  └─ watchdog                                   [Module]    — cooperative IWDG refresh
   │
   ├─ DriverLayer                                   [Component]
   │  ├─ mfrc522                                    [Module]    — SPI + ISO 14443-3A
   │  ├─ servo                                      [Module]    — TIM2 PWM
   │  └─ lora_e5                                    [Module]    — UART AT, DMA RX, line parser
   │
   ├─ RTOS                                          [Component]
   │  ├─ InternalTask                               [Process]   — owns the lock domain
   │  └─ CommTask                                   [Process]   — owns the LoRa link
   │
   └─ VendorBSP                                     [Component]
      ├─ STM32 HAL                                  [Library]
      ├─ CMSIS                                      [Library]
      └─ FreeRTOS + CMSIS-OS v2                     [Library]

Relationships
─────────────
InternalTask  —reads UID—►        mfrc522
InternalTask  —drives—►           servo
InternalTask  —drives—►           LD3 LED
InternalTask  —card_event_t (q_tx)─►   CommTask
CommTask      —auth_response_t (q_auth_resp)──►  InternalTask
CommTask      —AT commands—►      lora_e5  —UART—►  LoRa-E5 mini
LoRa-E5 mini  —UART RX (DMA + idle)—► lora_e5  —line[…] (q_lora_lines)─► CommTask
app           —uses—►             protocol, rtc_util, watchdog
mfrc522, servo, lora_e5  —use—►   STM32 HAL
InternalTask, CommTask   —run on—► FreeRTOS
```

### 2.2 Visual diagram

```mermaid
graph TB
    subgraph HW["Hardware"]
        MCU[STM32L412KBUx]
        RFID[MFRC522 RFID]
        SRV[Servo]
        LORAHW[LoRa-E5 mini]
        LED[LD3 LED]
    end

    subgraph TASKS["FreeRTOS tasks"]
        IT[InternalTask<br/>lock domain]
        CT[CommTask<br/>LoRa domain]
    end

    subgraph APP["Application layer"]
        APPC[app.c<br/>state machine + queues]
        PROTO[protocol.c<br/>card_event_t, CRC]
        RTC[rtc_util.c]
        WD[watchdog.c]
    end

    subgraph DRV["Driver layer"]
        MFRCDRV[mfrc522.c]
        SERVODRV[servo.c]
        LORADRV[lora_e5.c]
    end

    subgraph BSP["Vendor BSP"]
        HAL[STM32 HAL / CMSIS]
        FRTOS[FreeRTOS + CMSIS-OS v2]
    end

    IT -->|read UID| MFRCDRV --> RFID
    IT -->|lock/unlock| SERVODRV --> SRV
    IT -->|on/off/blink| LED
    IT -->|q_tx<br/>card_event_t| CT
    CT -->|q_auth_resp<br/>auth_response_t| IT
    CT -->|AT commands| LORADRV --> LORAHW
    LORAHW -.->|UART RX, DMA + idle| LORADRV
    LORADRV -->|q_lora_lines| CT

    IT --- APPC
    CT --- APPC
    APPC --> PROTO
    APPC --> RTC
    APPC --> WD

    MFRCDRV --> HAL
    SERVODRV --> HAL
    LORADRV --> HAL
    HAL --> MCU
    FRTOS --> MCU
```

### 2.3 Module responsibilities

| Module | Header | Responsibility |
|---|---|---|
| `app` | `app.h` | Creates queues, spawns task bodies, owns the authorization state machine, derives the unique `device_id` from the MCU UID. |
| `protocol` | `protocol.h` | Defines all on‑air structs (`card_event_t`, `auth_response_t`, `time_sync_t`), CRC‑16/CCITT‑FALSE, hex codec for AT payloads. |
| `mfrc522` | `mfrc522.h` | Bit‑bangs the MFRC522 over SPI1 (with software CS), implements REQA + cascade‑level‑1 anticollision. **4‑byte UIDs only** in this version. |
| `servo` | `servo.h` | Thin wrapper over `__HAL_TIM_SET_COMPARE` on TIM2 CH1; tunable `SERVO_LOCKED_US` / `SERVO_UNLOCKED_US` constants. |
| `lora_e5` | `lora_e5.h` | UART1 + circular DMA + idle‑line line parser, AT‑command driver for LoRa P2P TEST mode. |
| `rtc_util` | `rtc_util.h` | Bidirectional Unix‑epoch ↔ STM32 RTC; intentionally avoids `mktime` to keep flash size down. |
| `watchdog` | `watchdog.h` | Cooperative IWDG refresh — kicks every task and only refreshes the hardware IWDG when **all** tasks have kicked recently. |

### 2.4 Inter‑task communication

All IPC is via CMSIS message queues, created in `app_init()`:

| Queue | Producer | Consumer | Item | Depth |
|---|---|---|---|---|
| `q_tx` | InternalTask | CommTask | `card_event_t` (24 B) | 16 |
| `q_auth_resp` | CommTask | InternalTask | `auth_response_t` (8 B) | 4 |
| `q_lora_lines` | UART RX ISR | CommTask | `char[LORA_LINE_MAX]` (96 B) | 8 |

`q_lora_lines` is fed from interrupt context — CMSIS‑OS v2 routes
`osMessageQueuePut` to the FromISR variant automatically when called from a
handler.

---

## 3. State machine

The node has two independent state machines that share state only through the
queues above.

### 3.1 Lock authorization lifecycle (InternalTask)

```mermaid
stateDiagram-v2
    [*] --> Idle
    Idle --> Idle: tick (100 ms)\nno card / poll fail
    Idle --> Detected: REQA + anticoll\nsucceeded → UID
    Detected --> Idle: same UID seen\n< 2 s ago (debounce)
    Detected --> AwaitDecision: enqueue REQUEST event\n(seq=N)\nblock on q_auth_resp
    AwaitDecision --> Open: response.decision==1\nresponse.seq==N
    AwaitDecision --> Reject: response.decision==0
    AwaitDecision --> Reject: 3 s elapsed\n(EVENT_TIMEOUT)
    Open: servo_unlock()\nLED on\nhold open_ms\nservo_lock()
    Reject: LED blink 6×120 ms
    Open --> Logged
    Reject --> Logged
    Logged: enqueue outcome event\n(same seq=N)\nmfrc522_halt()
    Logged --> Idle
```

**Timing:**
- Polling cadence: 100 ms.
- Same‑UID debounce: 2 s.
- Auth wait timeout: `APP_AUTH_TIMEOUT_MS = 3000 ms`.
- Default open time: `APP_DEFAULT_OPEN_MS = 3000 ms` (overridden by
  `auth_response_t.open_ms` if non‑zero).

**Watchdog discipline:** `watchdog_kick(WD_TASK_INTERNAL)` is called on every
loop iteration *and* during the inner `Open` hold loop, so the cooperative
IWDG refresh in `watchdog_service()` keeps firing even during long unlock
windows.

### 3.2 LoRa transceiver lifecycle (CommTask)

```mermaid
stateDiagram-v2
    [*] --> Booting
    Booting --> Configuring: osDelay 1.5 s\n(let LoRa-E5 boot)
    Configuring --> Ready: AT+MODE=TEST\nAT+TEST=RFCFG,...\nAT+TEST=RXLRPKT
    Ready --> RX: continuous listen
    RX --> RX: +TEST: RX "..."\ndispatch by msg_type[0]
    RX --> Sending: q_tx non-empty\n!lora_tx_busy → AT+TEST=TXLRPKT\nlora_tx_busy=1
    Sending --> RX: +TEST: TX DONE\nlora_tx_busy=0\nAT+TEST=RXLRPKT
```

The `lora_tx_busy` flag in `app.c` gates `q_tx` drains so we never issue a
second `TXLRPKT` before the first is complete. The `+TEST: TX DONE` line
dispatcher both clears the flag and re‑arms RX.

### 3.3 End‑to‑end sequence (happy path)

```mermaid
sequenceDiagram
    participant U as User
    participant L as Lock
    participant G as Gateway
    U->>L: tap RFID card
    L->>L: REQA + anticoll → UID
    L->>L: enqueue REQUEST(seq=N)
    L->>G: card_event_t {seq=N, event=REQUEST}
    G->>G: lookup UID in allow-list
    G->>L: auth_response_t {seq=N, decision=1, open_ms=3000}
    L->>L: servo_unlock(), LED on
    Note over L: hold 3 s
    L->>L: servo_lock(), LED off
    L->>G: card_event_t {seq=N, event=GRANTED}
```

For a denied / timed‑out scan the same shape applies but the second
`card_event_t` carries `event = DENIED` or `event = TIMEOUT`. The `seq` ties
the request and outcome together so the gateway can build the audit log even
if frames arrive out of order.

---

## 4. Gateway developer guide

The gateway is the partner device on the other end of the LoRa P2P link. It is
responsible for: authorizing cards, pushing time updates, and forwarding all
events to the backend. This chapter is everything you need to implement the
gateway side without reading the lock firmware source.

### 4.1 LoRa‑E5 configuration

The gateway must run a Seeed LoRa‑E5 (or any module speaking the same AT‑command
dialect) configured **identically** to the lock. The lock issues these
commands at boot:

```
AT
AT+MODE=TEST
AT+TEST=RFCFG,868,SF7,125,12,15,14,ON,OFF,OFF
AT+TEST=RXLRPKT
```

Decoded:

| Parameter | Value | Meaning |
|---|---|---|
| F | `868` | Carrier frequency 868 MHz (EU868). Change to 915 / 923 / 433 to match your region. |
| SF | `SF7` | Spreading factor 7 (fastest, ≈ 50 ms airtime for 24 B). |
| BW | `125` | Bandwidth 125 kHz. |
| TXPR | `12` | TX preamble length. |
| RXPR | `15` | RX preamble length. |
| POW | `14` | TX power 14 dBm. |
| CRC | `ON` | Enable PHY‑level CRC (in addition to our app CRC). |
| IQ | `OFF` | Symmetric IQ (P2P, not LoRaWAN). |
| NET | `OFF` | Private sync word (`0x12`). The gateway must use the same setting. |

These values live as `#define`s in [Core/Inc/lora_e5.h](../Core/Inc/lora_e5.h)
(`LORA_FREQ_MHZ`, `LORA_SF`, `LORA_BW`, `LORA_TX_POWER_DBM`, `LORA_PUBLIC_NET`,
…). Any deviation between gateway and lock means the link will not work.

### 4.2 Wire format conventions

- All structs are **packed** (`#pragma pack(push, 1)` in C terms — no padding
  bytes inserted by the compiler).
- All multi‑byte integers are **little‑endian** (matches Cortex‑M default).
- The first byte is always `msg_type`, used to dispatch.
- The last two bytes are always a **CRC‑16/CCITT‑FALSE** computed over all
  preceding bytes of the struct.
- Frames are sent over the AT interface as **uppercase hex** with no separators
  inside `AT+TEST=TXLRPKT="…"`. A 24‑byte struct produces 48 hex chars.

### 4.3 Data structures

#### 4.3.1 `MSG_CARD_EVENT (0x01)` — device → gateway

The lock sends this struct **twice per scan**:

1. Immediately after a successful card read, with `event = EVENT_REQUEST` —
   this is both the *authorization request* and the *audit‑trail entry that
   says the card was tapped*.
2. After the decision (or timeout), with `event = EVENT_GRANTED |
   EVENT_DENIED | EVENT_TIMEOUT`. The `seq` is the same as the first
   message so the gateway can correlate.

| Offset | Size | Field | Type | Notes |
|---|---|---|---|---|
| 0 | 1 | `msg_type` | uint8 | Always `0x01` |
| 1 | 2 | `seq` | uint16 LE | Unique per scan; both messages of the pair share it |
| 3 | 4 | `device_id` | uint32 LE | Derived from MCU 96‑bit UID — stable per device, unique per chip |
| 7 | 4 | `timestamp` | uint32 LE | Unix epoch (seconds, UTC) at the moment of the read; **0** if RTC has never been set |
| 11 | 1 | `uid_length` | uint8 | Always `4` in this version (Mifare Classic / NTAG cascade level 1) |
| 12 | 10 | `uid` | uint8[10] | Card UID, only `uid_length` bytes are valid; remainder is undefined |
| 22 | 2 | `crc16` | uint16 LE | CRC‑16/CCITT‑FALSE over bytes 0..21 |

Total: **24 bytes**.

`event` values (lives in `uid[9]` slot of the struct? no — see C definition
below; field is named `event` and sits between `uid` and `crc16`):

```c
#pragma pack(push, 1)
typedef struct {
    uint8_t  msg_type;     // 0x01
    uint16_t seq;
    uint32_t device_id;
    uint32_t timestamp;
    uint8_t  uid_length;
    uint8_t  uid[10];
    uint8_t  event;        // 0=REQUEST, 1=GRANTED, 2=DENIED, 3=TIMEOUT, 4=OFFLINE
    uint16_t crc16;
} card_event_t;            // sizeof == 24
#pragma pack(pop)
```

| `event` | Constant | Sent when |
|---|---|---|
| 0 | `EVENT_REQUEST` | Card just tapped, awaiting decision |
| 1 | `EVENT_GRANTED` | Decision was granted; servo opened |
| 2 | `EVENT_DENIED` | Decision was denied; lock stayed closed |
| 3 | `EVENT_TIMEOUT` | No response from gateway within 3 s |
| 4 | `EVENT_OFFLINE` | Reserved for future use (e.g. queue overflow) |

#### 4.3.2 `MSG_AUTH_RESPONSE (0x02)` — gateway → device

The gateway sends this in reply to a `MSG_CARD_EVENT` with
`event = EVENT_REQUEST`. The lock has a 3‑second window from the moment it
sent the request — replies arriving later are silently dropped.

| Offset | Size | Field | Type | Notes |
|---|---|---|---|---|
| 0 | 1 | `msg_type` | uint8 | Always `0x02` |
| 1 | 2 | `seq` | uint16 LE | **Must echo** the `seq` of the corresponding REQUEST |
| 3 | 1 | `decision` | uint8 | `0` = denied, `1` = granted; any other value treated as denied |
| 4 | 2 | `open_ms` | uint16 LE | How long to keep the lock open in milliseconds; `0` = use device default (3 s); recommended range 1000..10000 |
| 6 | 2 | `crc16` | uint16 LE | CRC‑16/CCITT‑FALSE over bytes 0..5 |

Total: **8 bytes**.

```c
#pragma pack(push, 1)
typedef struct {
    uint8_t  msg_type;     // 0x02
    uint16_t seq;
    uint8_t  decision;
    uint16_t open_ms;
    uint16_t crc16;
} auth_response_t;         // sizeof == 8
#pragma pack(pop)
```

#### 4.3.3 `MSG_TIME_SYNC (0x04)` — gateway → device

Pushed by the gateway whenever it wants to update the lock's RTC. Recommended
cadence: once at gateway boot, once per hour thereafter, and once after every
NTP correction. The lock writes the value directly into its RTC; values older
than 1970‑01‑01 obviously make no sense.

| Offset | Size | Field | Type | Notes |
|---|---|---|---|---|
| 0 | 1 | `msg_type` | uint8 | Always `0x04` |
| 1 | 4 | `timestamp` | uint32 LE | Unix epoch (seconds, UTC) |
| 5 | 2 | `crc16` | uint16 LE | CRC‑16/CCITT‑FALSE over bytes 0..4 |

Total: **7 bytes**.

```c
#pragma pack(push, 1)
typedef struct {
    uint8_t  msg_type;     // 0x04
    uint32_t timestamp;
    uint16_t crc16;
} time_sync_t;             // sizeof == 7
#pragma pack(pop)
```

### 4.4 CRC algorithm

**CRC‑16/CCITT‑FALSE** (also known as CRC‑16/AUTOSAR):

| Parameter | Value |
|---|---|
| Width | 16 |
| Polynomial | `0x1021` |
| Init | `0xFFFF` |
| RefIn | false |
| RefOut | false |
| XorOut | `0x0000` |
| Check (`"123456789"`) | `0x29B1` |

Reference implementation (any language port should produce identical bytes):

```c
uint16_t crc16(const uint8_t *data, size_t len) {
    uint16_t crc = 0xFFFF;
    for (size_t i = 0; i < len; i++) {
        crc ^= (uint16_t)data[i] << 8;
        for (int b = 0; b < 8; b++) {
            crc = (crc & 0x8000) ? (uint16_t)((crc << 1) ^ 0x1021)
                                 : (uint16_t)(crc << 1);
        }
    }
    return crc;
}
```

The CRC is stored **little‑endian** at the tail of every struct: low byte at
offset `N‑2`, high byte at offset `N‑1`.

### 4.5 Hex encoding for AT commands

The LoRa‑E5 expects payloads as uppercase hex inside double quotes. To send a
24‑byte `card_event_t`, the gateway issues:

```
AT+TEST=TXLRPKT,"010300DEADBEEF……"\r\n
```

…and waits for `+TEST: TX DONE` before reissuing `AT+TEST=RXLRPKT`. Same on
the lock side — the order of operations is identical regardless of who is
transmitting.

Lower‑case hex from older firmware is also accepted by the lock’s parser, but
the lock itself emits uppercase.

### 4.6 Behavior specification

#### 4.6.1 On receiving `MSG_CARD_EVENT` with `event = EVENT_REQUEST`

1. **Validate**: check `crc16` matches; check `msg_type == 0x01`. Drop
   silently on mismatch.
2. **Identify**: look up `(device_id, uid[0..uid_length])` in the access
   policy. The lock does not maintain its own allow‑list; the gateway is the
   sole authority.
3. **Decide**: produce `decision = 1` if the user is allowed, `0` otherwise.
   Optionally choose a non‑default `open_ms` — e.g. longer for a service door,
   shorter for a turnstile.
4. **Reply** with a `MSG_AUTH_RESPONSE` echoing the `seq` from the request.
   Send within 3 seconds or the lock will treat it as `EVENT_TIMEOUT` and
   ignore the late response.
5. **Forward** the request upstream (HTTP / MQTT / whatever the backend
   expects) so the entry is logged with timestamp and decision.

#### 4.6.2 On receiving `MSG_CARD_EVENT` with `event ∈ {GRANTED, DENIED, TIMEOUT}`

This is the **outcome message** that follows the request. Treat it as the
authoritative audit log entry for what actually happened at the door:

- `GRANTED` — the lock physically opened.
- `DENIED` — the lock blinked red and stayed shut. The gateway already knew
  this from its own response, but receiving the outcome confirms the lock
  acted on it (rather than e.g. having been reset between request and
  response).
- `TIMEOUT` — the lock did not get the response in time. Possible causes:
  RF link drop, gateway crash, gateway backend slow. Useful as a
  monitoring signal.

The `seq` correlates this message with the earlier REQUEST. The gateway should
keep a short‑lived map (TTL ~30 s) of `seq → user/decision` and merge the
outcome into the corresponding log row before flushing to the backend.

#### 4.6.3 Sending `MSG_TIME_SYNC`

- Push immediately after the lock first appears on RF (if the gateway has any
  way to detect that — e.g. on receiving the very first `MSG_CARD_EVENT` from
  a `device_id` it hasn't seen in some window).
- Push periodically — every hour is plenty given STM32 RTC drift.
- Push after the gateway's own clock changes (NTP step, manual update).

The lock writes the new value into its RTC and immediately starts using it
for the `timestamp` field of subsequent events.

#### 4.6.4 On TX collision

The link is half‑duplex and unmanaged — there is no MAC layer, no ACKs, no
back‑off. If the gateway transmits while the lock is also transmitting, both
frames are lost. In practice this is rare because the lock only transmits in
the seconds following a card tap, but for high‑traffic deployments add a
random 100–500 ms back‑off on the gateway before sending downlinks.

If the lock misses an `auth_response_t` due to collision, the user simply
re‑taps and the request is repeated.

### 4.7 Worked example

A user taps a card with UID `04 A2 5F 7B` at `2026‑05‑10 14:23:00 UTC` on a
device with `device_id = 0xCAFEBABE`. The `seq` for this scan is `0x0042`.

The lock builds a `card_event_t`:

| Field | Value | Bytes (LE) |
|---|---|---|
| msg_type | 0x01 | `01` |
| seq | 0x0042 | `42 00` |
| device_id | 0xCAFEBABE | `BE BA FE CA` |
| timestamp | 0x6840FEC4 (1715350080) | `C4 FE 40 68` |
| uid_length | 4 | `04` |
| uid | `04 A2 5F 7B 00 00 00 00 00 00` | `04 A2 5F 7B 00 00 00 00 00 00` |
| event | EVENT_REQUEST = 0 | `00` |
| crc16 | computed over the above 22 bytes | (`XX YY`) |

Bytes 0..21 in hex: `0142 00 BEBAFECA C4FE4068 04 04A25F7B0000000000 00`

Computing CRC‑16/CCITT‑FALSE over those 22 bytes gives — for example —
`0xA3F4`, encoded as `F4 A3` little‑endian.

Full 24‑byte frame: `01 4200 BEBAFECA C4FE4068 04 04A25F7B0000000000 00 F4A3`

AT command issued by the lock:

```
AT+TEST=TXLRPKT,"014200BEBAFECAC4FE406804A25F7B000000000000F4A3"
```

The gateway receives this as the line:

```
+TEST: RX "014200BEBAFECAC4FE406804A25F7B000000000000F4A3"
```

The gateway:
1. Verifies the CRC passes.
2. Looks up `(0xCAFEBABE, 04 A2 5F 7B)` in its allow‑list → granted, 5 s open.
3. Builds `auth_response_t`: msg_type `02`, seq `42 00`, decision `01`,
   open_ms `88 13` (`0x1388 = 5000`), crc `?? ??`.
4. Sends `AT+TEST=TXLRPKT,"02 4200 01 8813 ????"` (CRC computed).
5. ~5 seconds later the gateway receives the outcome message — same
   `seq=0x0042`, `event=EVENT_GRANTED=01`.

### 4.8 Reference test vectors

Useful for unit‑testing the gateway parser. CRC computed with the algorithm
in §4.4 over the bytes shown.

| Description | Bytes (no CRC) | CRC (LE bytes) |
|---|---|---|
| Empty CRC test (`"123456789"`) | `31 32 33 34 35 36 37 38 39` | `B1 29` (i.e. CRC = 0x29B1) |
| `auth_response_t` granted, seq 1, default open | `02 0100 01 0000` | TBD by impl |
| `time_sync_t` t=0 | `04 00000000` | TBD by impl |

(Recompute the “TBD” values once your implementation is in place; the lock
firmware computes them at runtime, so they are not hard‑coded.)

---

## Appendix A — File map

| Path | Purpose |
|---|---|
| `Core/Inc/app.h`, `Core/Src/app.c` | Application entry, queues, state machine |
| `Core/Inc/protocol.h`, `Core/Src/protocol.c` | Wire format, CRC, hex codec |
| `Core/Inc/mfrc522.h`, `Core/Src/mfrc522.c` | RFID reader driver |
| `Core/Inc/servo.h`, `Core/Src/servo.c` | Servo PWM helpers |
| `Core/Inc/lora_e5.h`, `Core/Src/lora_e5.c` | LoRa‑E5 AT driver |
| `Core/Inc/rtc_util.h`, `Core/Src/rtc_util.c` | Epoch ↔ RTC |
| `Core/Inc/watchdog.h`, `Core/Src/watchdog.c` | Cooperative IWDG |
| `SmartLockIOT.ioc` | CubeMX peripheral / pin / RTOS configuration |
| `CMakeLists.txt` | Top‑level build — application sources go here |
| `cmake/stm32cubemx/CMakeLists.txt` | CubeMX‑managed; do not hand‑edit |

## Appendix B — Tunable constants

| Constant | File | Default | Effect |
|---|---|---|---|
| `SERVO_LOCKED_US` | `servo.h` | 1000 | Servo pulse width (µs) when locked |
| `SERVO_UNLOCKED_US` | `servo.h` | 2000 | Servo pulse width (µs) when unlocked |
| `APP_DEFAULT_OPEN_MS` | `app.h` | 3000 | Open dwell when gateway sends `open_ms = 0` |
| `APP_AUTH_TIMEOUT_MS` | `app.h` | 3000 | How long to wait for `auth_response_t` before declaring TIMEOUT |
| `APP_WD_TASK_TIMEOUT_MS` | `app.h` | 4000 | Per‑task heartbeat budget; must be < hardware IWDG period (~8 s) |
| `LORA_FREQ_MHZ` / `LORA_SF` / `LORA_BW` / `LORA_TX_POWER_DBM` | `lora_e5.h` | 868 / 7 / 125 / 14 | RF parameters — must match the gateway |
| `LORA_PUBLIC_NET` | `lora_e5.h` | 0 | Sync word (0 = private 0x12, 1 = public 0x34) |
