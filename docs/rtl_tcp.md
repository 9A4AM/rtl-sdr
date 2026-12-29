# rtl_tcp — multi-client I/Q server, JSON API and web control

`rtl_tcp` is the multi-client I/Q streaming server in this repository. One RTL-SDR
dongle can be shared by several SDR clients at the same time, with optional
read-only streams, a built-in JSON/SSE/WebSocket control API, a browser control
page, upconverter offset support, health reporting, a Unix control socket, and
configuration files.

![rtl_tcp web control](rtl_tcp_control.png)

*The built-in `rtl_tcp` control page with full-width frequency controls,
relative/actual frequency readout, tuning-step buttons, upconverter panel, and
device controls.*

![rtl_tcp frequency and upconverter controls](rtl_tcp_frequency.png)

*Frequency and upconverter section: formatted relative and actual frequencies,
fine/coarse tuning, and live upconverter offset editing.*

## Features

- **Multi-client:** up to 8 concurrent I/Q clients (`-c`), each with its own
  sender thread and ring-buffer cursor. A slow client does not stall the others.
- **Two ports per dongle:** the control + IQ port (`-p`, default `1234`) accepts
  the standard rtl_tcp commands; the read-only IQ port (`-r`, default `1235`)
  streams the same data but ignores commands. Set `-r 0` to disable it.
- **Standard rtl_tcp protocol:** RTL0 header, unsigned 8-bit interleaved I/Q,
  and standard command bytes including `0x01` tune, `0x02` sample rate, `0x09`
  direct sampling, `0x0e` bias-T, etc.
- **Upconverter offset (`-u`):** all tune requests — startup `-f`, the rtl_tcp
  tune command, and HTTP API `frequency` writes — are treated as relative to the
  configured upconverter offset.
- **JSON control API + web UI:** `/api/settings`, individual `/api/<field>`
  endpoints, SSE `/api/events`, WebSocket `/api/ws`, and a built-in control page.
- **Health endpoint:** `/health` (alias `/api/health`) reports `200` only while
  initialized and USB capture is running, and `503` if not ready or capture stops.
- **Unix control socket (`-S`):** optional local socket exposing the same
  HTTP/JSON/health API, independent of the TCP web port (`-w`).
- **Unix-domain IQ stream (`-U` / `--unix-iq-socket`):** optional local
  AF_UNIX stream listener speaking the standard RTL-TCP protocol (RTL0 header,
  unsigned 8-bit I/Q, command bytes), independent of `-S`.
- **Digital bundle listeners (`--digital-port`, `--digital-socket`):** opt-in
  versioned, big-endian, length-prefixed 12 kHz real-audio channel server for
  co-located WebSDR-ng digital decoders (format 0, 1–16 channels per
  connection). Disabled by default; never changes `-p`, `-r`, or `-S`.
- **Configuration file (`-C` / `--config`):** key/value options loaded before
  CLI parsing, with CLI options overriding file values.
- **Docker image:** the release container image includes `rtl_tcp`,
  `rtl_tcp_sentinel`, and `curl`.

For multi-dongle supervision and one aggregated web UI across several dongles,
see the companion guide [`docs/rtl_tcp_sentinel.md`](rtl_tcp_sentinel.md).

## Build and install

From the repository root:

```bash
cmake -S . -B build -DBUILD_TESTING=ON -DENABLE_VKFFT=OFF
cmake --build build --parallel 4
ctest --test-dir build --output-on-failure --timeout 60
sudo cmake --install build --prefix /usr/local
```

The installed binary is `/usr/local/bin/rtl_tcp`. Production-only builds can use
`-DBUILD_TESTING=OFF`.

## Quick start

```bash
# Tune to 7.1 MHz through a 125 MHz upconverter (hardware tunes 132.1 MHz),
# expose control + IQ on 1234, read-only IQ on 1235, web control on 8090.
rtl_tcp -a 0.0.0.0 -p 1234 -r 1235 -w 8090 \
  -f 7.1M -u 125M -s 2.048M -d 0 -P 0 -c 8
```

Open `http://<server-ip>:8090/` for the web page, or point an SDR client at
`<server-ip>:1234` (or `1235` for a display-only read-only stream).

## Command-line parameters

| Option | Meaning | Default |
|--------|---------|---------|
| `-a <addr>` | Listen address for IQ and HTTP servers | `127.0.0.1` |
| `-p <port>` | Control + IQ TCP port | `1234` |
| `-r <port>` | Read-only IQ stream port; `0` disables | `1235` |
| `-f <Hz>` | Startup center frequency, relative to `-u` | `100000000` |
| `-u <Hz>` | Upconverter offset added to all tune requests | `0` |
| `-g <dB>` | Tuner gain; `0` = automatic gain, non-zero = manual | `0` |
| `-s <Hz>` | Sample rate | `2048000` |
| `-b <n>` | Number of USB transfer buffers | library default (15) |
| `-L <bytes>` | USB transfer buffer length and ring slot stride; multiple of 512, max 262144 | `65536` |
| `-n <slots>` | Ring buffer slots; rounded up to a power of two | `512` |
| `-d <index\|serial>` | Device index or USB serial | `0` |
| `-P <ppm>` | Frequency correction in ppm | `0` |
| `-A` | Enable RTL2832 digital AGC | off |
| `-T` | Enable bias-T on GPIO pin 0 (supported dongles) | off |
| `-D` | Enable direct sampling input 2/Q at startup | off |
| `-K` | Apply Linux kernel `rtl2832_sdr.c` SDR init sequence at startup | off |
| `-c <clients>` | Maximum concurrent IQ clients (1–8) | `8` |
| `-w <port>` | TCP HTTP JSON/web control port; `0` disables | `8090` |
| `-S <path>` | Unix-domain control socket serving the same HTTP/JSON/health API | disabled |
| `-U <path>` | Unix-domain IQ stream socket speaking standard RTL-TCP | disabled |
| `--unix-iq-socket <path>` | Long alias for `-U` | disabled |
| `--digital-port <port>` | TCP digital bundle listener; `0` disables | `0` |
| `--digital-socket <path>` | Unix-domain digital bundle listener | disabled |
| `-C <file>` | Read `key = value` config file; CLI options override file | — |

`-f`, `-u`, and `-s` accept `k`/`M`/`G` suffixes (`7.1M`, `125M`, `2.048M`).
`-D` enables direct sampling mode 2 (Q input); the config file can also select
mode `0`, `1`, or `2`. `-K` applies the Linux kernel `rtl2832_sdr.c` init
sequence after normal setup and restores the requested direct sampling, center
frequency, digital AGC, and bias-T settings.

The ring slot stride is right-sized to `-L` (default 65536 bytes), so the
default 512-slot ring allocates 32 MiB instead of 512 × 256 KiB. `-L` is still
capped at 256 KiB, must be a multiple of 512, and gapped/odd/oversized USB
callbacks are rejected explicitly rather than silently truncated.

## Configuration file

`rtl_tcp -C /etc/rtl_tcp.conf`, `-C/etc/rtl_tcp.conf`, `--config <file>`, and
`--config=<file>` are supported. The config file is loaded before command-line
parsing, so any CLI option overrides the file regardless of argument order.

```ini
# /etc/rtl_tcp.conf
address = 0.0.0.0
port = 1234
readonly_port = 1235
http_port = 8090
control_socket = /run/rtl_tcp/dongle0.sock
unix_iq_socket = /run/rtl_tcp/dongle0.iq.sock
digital_port = 0
digital_socket = /run/rtl_tcp/dongle0.digital.sock
frequency = 7.1M
upconverter = 125M
sample_rate = 2.048M
gain = 0
device = 0
ppm = 0
digital_agc = false
bias_tee = false
direct_sampling = 0
kernel_init = false
buffers = 32
transfer_buffer_length = 65536
ring_slots = 1000
max_clients = 8
```

Syntax and validation:

- One `key = value` or `key value` per line; blank lines and lines starting with
  `#` or `;` are ignored.
- Keys are case-insensitive; `-` and `_` are equivalent.
- Frequency values accept `k`/`M`/`G` suffixes.
- Invalid keys, malformed lines, or out-of-range values fail startup with a
  `file:line` error.
- A `device` may be an index or a serial string; serials are more stable across
  USB replug when unique.

### Config keys

| Key(s) | Meaning | Default / range |
|--------|---------|-----------------|
| `address`, `addr`, `listen`, `listen_address` | Listen address | `127.0.0.1` |
| `port`, `control_port` | Control + IQ port | `1234` |
| `readonly_port`, `ro_port` | Read-only IQ port; `0` disables | `1235` |
| `http_port`, `web_port` | TCP HTTP web/API port; `0` disables | `8090` |
| `control_socket`, `socket`, `unix_socket` | Unix control socket path (max 107 chars) | disabled |
| `unix_iq_socket`, `iq_unix_socket`, `stream_socket` | Unix standard RTL-TCP IQ socket path (max 107 chars) | disabled |
| `digital_port` | TCP digital bundle port; `0` disables | `0` |
| `digital_socket` | Unix digital bundle socket path (max 107 chars) | disabled |
| `frequency`, `freq` | Startup center frequency, relative to upconverter | `100000000` |
| `upconverter`, `upconverter_hz` | Upconverter offset added to all tune requests | `0` |
| `sample_rate`, `samplerate`, `srate` | Sample rate | `2048000` |
| `gain` | Tuner gain in dB; `0` = auto | `0` |
| `device`, `dev`, `device_index` | Device index or serial | `0` |
| `ppm`, `ppm_error` | Frequency correction in ppm | `0` |
| `digital_agc`, `agc` | RTL2832 digital AGC boolean | off |
| `bias_tee`, `biastee` | Bias-T boolean | off |
| `direct_sampling`, `direct` | `0` off, `1` I-ADC, `2` Q-ADC, or boolean (`true` = `2`) | `0` |
| `kernel_init`, `kernel_sdr_init`, `kernel_sdr` | Apply Linux kernel SDR init sequence boolean | off |
| `buffers`, `num_buffers`, `buf_num` | USB transfer buffers | library default |
| `transfer_buffer_length`, `xfer_buf_len`, `buf_len` | USB buffer length and ring slot stride; multiple of 512 | `65536`, max `262144` |
| `ring_slots`, `slots` | Ring slots, rounded up to power of two | `512`, max `65536` |
| `max_clients`, `clients` | Concurrent IQ client limit | `8`, range 1–8 |

## Upconverter offset semantics

`-u <Hz>` / `upconverter = <Hz>` adds a fixed offset to every tune request:

- Startup `-f 1000000` with `-u 125000000` tunes hardware to `126000000` Hz.
- rtl_tcp protocol tune command `0x01` with `1000000` also tunes hardware to
  `126000000` Hz.
- HTTP `frequency` writes are also relative: `POST {"frequency":1000000}`
  tunes hardware to `126000000` Hz.

The HTTP settings JSON exposes both sides:

- `frequency` — requested/logical frequency relative to the upconverter
- `actual_frequency` — actual hardware center frequency (`frequency + upconverter`)
- `upconverter` — configured offset

Changing `upconverter` through the API/web UI applies live and retunes the
hardware to keep the relative `frequency` unchanged. Sums that exceed the
32-bit frequency range are rejected.

## Health endpoint

`GET /health` and `GET /api/health`:

Healthy after initialization, dongle open/configuration, and async USB capture
start:

```http
HTTP/1.1 200 OK
Content-Type: application/json

{"ok":true,"status":"healthy","dongle_initialized":true}
```

Unhealthy before init, during shutdown, or if USB capture stops (for example a
dongle unplug/USB device-lost error):

```http
HTTP/1.1 503 Service Unavailable
Content-Type: application/json

{"ok":false,"status":"unhealthy","dongle_initialized":false,"error":"not ready"}
```

When `rtlsdr_read_async()` stops unexpectedly, `rtl_tcp` logs a warning like
`WARNING: USB capture stopped (-1); health is now unhealthy.` The process stays
alive and unhealthy until restarted; it does not reinitialize the dongle
automatically. If you use `rtl_tcp_sentinel`, its aggregate `/health` becomes
`503` while any enabled child is unhealthy.

**Web port disabled:** `-w 0` / `http_port = 0` prevents the TCP HTTP server
(and its `/health`) from starting. A `-S <path>` Unix control socket is
independent and still serves `/health` when configured.

## Local control socket

`-S /run/rtl_tcp/dongle0.sock` (or `control_socket = ...`) starts a local
Unix-domain server exposing the same HTTP API, SSE/WebSocket endpoints, and
`/health`, without opening a TCP web port. The socket is created with mode
`0660`; an existing socket file is replaced, while an existing non-socket path
is rejected. It is removed on clean shutdown.

```bash
curl --unix-socket /run/rtl_tcp/dongle0.sock http://localhost/health
curl --unix-socket /run/rtl_tcp/dongle0.sock http://localhost/api/settings
curl --unix-socket /run/rtl_tcp/dongle0.sock \
  -X POST http://localhost/api/frequency \
  -H 'Content-Type: application/json' -d '{"value": 7100000}'
```

## Unix-domain IQ stream socket

`-U /run/rtl_tcp/dongle0.iq.sock` (or `--unix-iq-socket` and config
`unix_iq_socket` / aliases `iq_unix_socket`, `stream_socket`) starts an optional
local AF_UNIX stream listener speaking the same standard RTL-TCP protocol as
`-p`: RTL0 header, unsigned 8-bit interleaved I/Q bytes, and command bytes
including tune/sample-rate/gain/etc. It uses the same ring, client table,
sender/command workers, reaper, overflow behavior, and shutdown path as TCP.
The `-S` `control_socket` remains HTTP/JSON/health only; the two sockets are
independent.

Lifecycle and permissions match the Unix control socket:

- The parent directory must already exist (it is not auto-created).
- An existing socket file is replaced; an existing non-socket path is rejected
  with an error.
- The socket is created with mode `0660`; paths longer than 107 bytes fail with
  a clear error.
- Clean shutdown unlinks the socket even while a Unix IQ client is connected;
  sender/command workers are woken, sockets closed, and threads joined before
  unlink/device close.
- Unix sockets are unavailable on Windows builds; `--unix-iq-socket` prints a
  warning and is ignored.

## Digital bundle server

For co-located WebSDR-ng digital decoders, `rtl_tcp` can serve pre-channelized
12 kHz **real** float32 USB audio instead of a full-band I/Q stream:

```bash
rtl_tcp -a 127.0.0.1 -f 100M -s 2.4M \
  --digital-port 1236 --digital-socket /run/rtl_tcp/dongle0.digital.sock
```

Both listeners are opt-in and disabled by default (`digital_port = 0`,
`digital_socket` empty). They never alter `-p`, `-r`, or `-S` behavior. The
optional TCP listener binds on the configured `-a` listen address and the
configured `digital_port`.

### Format 0 audio and capture requirements

- One connection submits one subscription request for 1–16 channels.
- Each channel has a unique client `channel_id`, absolute logical RF `freq_hz`
  (same upconverter semantics as standard tune commands), `output_rate_hz`
  (must be `12000` for format 0), and requested `bandwidth_hz` (0 defaults to
  6000; accepted range 6000..9600 Hz).
- The capture sample rate must be an exact multiple of 24000 Hz with ratio
  1..4096 (for example 2.4 MHz = 100 × 24 kHz); otherwise the request is
  rejected with a structured error frame. `2048000` is not compatible.
- Every request is validated before any channel starts: magic/version,
  format, bounded count, unique IDs, capture rate, per-channel window fit
  inside the capture band with margin, and the capture DC guard. The channel
  window is `[freq_hz, freq_hz + bandwidth]`; expanding it by 200 Hz must not
  contain the capture center (the WebSDR/mfsk-core DC placement guard). A
  rejected request receives an ERROR frame and close; channels never partially
  start.
- Format 0 output is normalized full-scale float32 (1.0 corresponds to the
  internal 16-bit full scale) at 12 kHz, dial at 0 Hz, USB passband roughly
  200..5800 Hz above the dial. It uses the shared capture-center DC notch and
  a complex DDC to 24 kHz followed by a Kaiser-window USB filter (125 dB
  stopband design target) and 2:1 decimation. Raw undecimated complex I/Q is
  not sent for format 0.

### Wire format (`RTLD` version 1)

All headers and numeric fields are **big-endian**. Format 0 data payloads are
raw big-endian IEEE-754 binary32 samples. Every frame has a 12-byte header:

| Offset | Size | Field |
|--------|------|-------|
| 0 | 4 | Magic bytes `RTLD` |
| 4 | 1 | Version (`1`) |
| 5 | 1 | Frame type: `1` request, `2` accepted metadata, `3` data, `4` error, `5` end |
| 6 | 2 | Flags (reserved, 0) |
| 8 | 4 | Body length in bytes |

Lengths are bounded and rejected before allocation or body reads: request
frames are at most 12 + 4 + 16×16 bytes, data frames carry at most 4096
samples per frame (the server emits 480-sample frames), status messages are at
most 240 bytes, and the protocol-level frame bound is 512 KiB (the capture
slot copy is bounded by `-L`, max 256 KiB).

**Request (type 1), body length 8 + 16×channel_count:**

| Field | Size |
|-------|------|
| format (`0`) | u16 |
| channel_count (`1..16`) | u16 |
| reserved (`0`) | u32 |
| per channel: `channel_id`, `freq_hz`, `output_rate_hz`, `bandwidth_hz` | 4 × u32 = 16 bytes |

**Accepted metadata (type 2), body length 36 + 16×channel_count:**
format u16, channel_count u16, capture_freq_hz u32 (logical center including
upconverter semantics), capture_sample_rate u32, capture_epoch u64,
output_rate_hz u32 (12000), group_delay_capture_samples u64, flags u32 (0), then
per channel 16 bytes: channel_id u32, freq_hz u32, bandwidth_hz u32, reserved
u32. `capture_epoch` starts at 1 and increments on every successful retune,
sample-rate change, or upconverter retune.

**Data (type 3), body length 28 + 4×sample_count:**
channel_id u32, output_rate_hz u32, sequence u64 (per-channel frame sequence,
starting at 0), capture_sample_index i64, sample_count u32 (1..480 emitted),
then `sample_count` big-endian float32 samples. Frame boundaries never shift
decoder slots; consecutive frames of a channel are contiguous.

`capture_sample_index` is the absolute capture-input complex-sample index of
the first output sample in the frame after fixed group-delay compensation:

```text
capture_sample_index =
    session_first_slot_start_sample
    + output_samples_before_frame * (capture_rate / 12000)
    - group_delay_capture_samples
```

`group_delay_capture_samples` (reported in ACCEPTED) combines the DDC FIR
delay and the USB FIR delay scaled back to capture samples, so clients can
align audio to UTC slots/networks without guessing.

**Error (type 4) / End (type 5), body length 4 + message_len:**
code u16, message_len u16 (≤240), UTF-8 message bytes.

- ERROR codes: `1` malformed, `2` version, `3` format, `4` channel count,
  `5` duplicate/invalid channel ID, `6` output rate, `7` bandwidth,
  `8` capture rate incompatible, `9` window out of band/filter margin,
  `10` capture DC guard, `11` resource failure, `12` request too large.
- END codes: `1` capture epoch changed (retune/rate change), `2` capture
  stream gap/ring overflow, `3` slow/disconnected client, `4` server shutting
  down, `5` protocol, `6` processing failure.

### Continuity, epochs, gaps and bounds

- The USB callback copies each capture buffer once into a bounded pool of
  immutable reference-counted slots. Standard IQ senders and digital bundle
  readers acquire/lease slots and send or process them without per-client
  full-slot copies; the ring lock protects only sequence metadata and slot
  reference counts, never DSP or socket I/O. If all bounded slots are pinned by
  slow readers, new callbacks are dropped as an explicit gap.
- Standard IQ send workers use per-client condition wakeups rather than one
  global condition broadcast; digital capture waiters use their own wake
  channel. Slow readers are disconnected/flagged as gaps without stalling
  other clients or the capture callback.
- Capture center, sample rate, and epoch are snapshotted at subscription time.
  Existing connections are never fed samples from two capture centers: a
  retune/rate/upconverter change advances the epoch and ends active connections
  with END `epoch`. New connections start in the new epoch. Two settle USB
  callbacks after an epoch change are hidden from digital readers while still
  served to standard I/Q clients.
- Slow clients have bounded request (5 s) and per-frame send (5 s) deadlines.
  A slow/failed reader is disconnected with best-effort END `slow` without
  stalling other digital clients or the USB callback. Ring overflow or
  rejected odd/oversized USB callbacks produce END `gap` rather than silently
  shifted audio.
- Each connection copies one input slot from the ring into a private buffer and
  shares that copy across all of its subscribed channels (no full-band copy per
  channel); DSP/socket I/O never runs under the ring lock. Per-connection
  buffers, 16-channel cap, 8-connection cap, and per-frame sizes are bounded.
- A ring callback copies/publishes under a short metadata lock; asset extraction
  and FIR/DSP work run on per-connection worker threads. Worker shutdown wakes
  waiters, shuts down sockets, joins threads, closes listeners, and unlinks Unix
  socket paths.

## Hardware-free tests

The CMake test suite (`tests/CMakeLists.txt`) includes deterministic,
hardware-free coverage for the new paths:

- `test_simd`: scalar/SSE2/AVX/AVX2+FMA dispatcher validation, forced-level
  kernel comparisons against the scalar reference, unavailable-level rejection,
  and cross-level DDC/USB spectral tests in the existing DSP test binaries.
- `test_digital_proto`: `RTLD/1` request/accepted/data/error/end encode/decode
  round trips, big-endian headers and float payloads, partial headers,
  magic/version/count/length/oversized rejection, and duplicate/DC/rate/band
  placement validation.
- `test_digital_dsp`: synthetic 12 kHz real-output tone passband and gain,
  below-dial image and out-of-band/alias rejection, edge/transition behavior,
  arbitrary chunk continuity, and multi-channel isolation.
- `test_digital_server`: fragmented request handling over AF_UNIX, accepted
  metadata, contiguous sequence/capture-index frames, TCP and Unix listeners,
  retune epoch END, gap END, invalid/oversized request errors, slow-reader
  disconnect while a healthy reader continues, and socket cleanup.
- `test_rtl_tcp`: Unix IQ socket lifecycle (non-socket rejection, stale socket
  replacement, mode `0660`, path-too-long, cleanup), RTL0 header/IQ/command
  exchange over AF_UNIX using the real rtl_tcp client engine with stubbed
  hardware, ring slot stride/odd/oversized callback handling, immutable
  ref-counted slot retention/pool-exhaustion behavior, and clean stop with a
  connected Unix IQ client.
- `tests/run_arm_qemu.sh`: optional local/CI helper that cross-compiles and
  runs `test_simd`, `test_dsp`, and `test_digital_dsp` on ARM64/ASIMD and
  ARMv7 (`-mfpu=neon` NEON TU with baseline scalar dispatcher) under
  `qemu-aarch64`/`qemu-arm`, including forced `RTL_SDR_SIMD=scalar`.

These are synthetic correctness tests; they are not real-dongle throughput
measurements. Linux ASan/UBSan and TSan runs cover the new tests in addition to
the standard CMake/ctest suite.

## SIMD dispatch

The DDC FIR, USB real-audio FIR, and AVX2+FMA stage-1 mixing kernels use
runtime-dispatched SIMD with four internal levels:

- `scalar`: portable C fallback for any architecture or old x86 CPU.
- `sse2`: x86 SSE2 4-float path (baseline x86-64; covers no-AVX CPUs).
- `avx`: x86 AVX 8-float path without FMA (Sandy/Ivy Bridge era).
- `avx2+fma`: AVX2+FMA 8-float fused path (Haswell and newer).
- `neon`: ARM NEON/ASIMD 4-float path (ARM64/Apple Silicon baseline; 32-bit
  ARM builds compile the NEON translation unit separately and require Linux
  `HWCAP_NEON` at runtime).

x86 selection checks CPUID and OSXSAVE/XCR0 (so YMM state is actually enabled
by the OS), defaults to the highest available supported level, and falls back
one level at a time. ARM64 selects NEON/ASIMD directly; NEON-enabled ARMv7
checks `HWCAP_NEON` and falls back to scalar on CPUs without NEON. Other
architectures use the scalar path. Set
`RTL_SDR_SIMD=scalar|sse2|avx|avx2|neon` to force an available level for
testing or diagnostics; unavailable requests are ignored. The filtered output remains
licensed under the same format/protocol contracts and is verified across all
available levels by the hardware-free tests above.

## Web control page

The built-in page is served at `/` or `/index.html` when `-w` is enabled:

- **Frequency:** full-width panel with formatted relative and actual frequency
  readouts plus exact Hz, a 1 Hz number input, tuning-step selector (`1 Hz` to
  `1 MHz`), slider with 100 Hz drag steps, and `−x10`, `−x2`, `−step`, `+step`,
  `+x2`, `+x10` buttons.
- **Upconverter:** editable offset in Hz; changing it applies live and retunes
  while keeping relative frequency unchanged; displays the configured offset.
- **Sample rate:** numeric Hz input.
- **Gain:** auto/manual mode, current gain in dB, gain slider, and independent
  RTL2832 digital AGC toggle.
- **Direct sampling:** off, I-ADC input 1, Q-ADC input 2.
- **Frequency correction and Bias-T:** PPM input and bias-T toggle.
- **IQ clients/ports:** connected client count and configured ports.
- **Auto refresh:** SSE stream enabled by default, or polling fallback.

The page has a collapsible full API reference and Python example embedded.

## JSON / HTTP API

Base URL: `http://<server-ip>:8090` (or use the Unix socket with
`curl --unix-socket`). Requests/responses are JSON; `POST` and `PUT` are
interchangeable. CORS is enabled (`Access-Control-Allow-Origin: *`). Successful
responses have `"ok": true`; errors have `"ok": false` and `"error"`.

### Endpoints

| Method | Endpoint | Description |
|--------|----------|-------------|
| `GET` | `/` or `/index.html` | Built-in HTML control page |
| `GET` | `/health` or `/api/health` | `200` healthy / `503` unhealthy |
| `GET` | `/api/settings`, `/api/status` | Full settings JSON |
| `GET` | `/api/<field>` | Single-field JSON for writable/read-only fields below |
| `GET` | `/api/ports` | Control/read-only/HTTP port object |
| `GET` | `/api/gains` | Supported gain values |
| `GET/POST/PUT` | `/api/settings` | Read or patch partial settings object |
| `POST/PUT` | `/api/<writable-field>` | `{"value": ...}` or `{"<field>": ...}` |
| `GET` | `/api/events` | SSE stream (`text/event-stream`) |
| `GET` | `/api/ws` | WebSocket upgrade |
| `OPTIONS` | any path | `204 No Content` + CORS headers |

Read-only fields can be fetched individually as `/api/<field>` or through
`/api/settings`: `actual_frequency`, `device_index`, `serial`,
`listen_address`, `kernel_init`, `unix_iq_socket`, `digital_port`,
`digital_socket`, `clients`, `max_clients`, `control_port`, `readonly_port`,
`http_port`, `tuner_type`, `gains`.

### Settings fields

| Field | Type | Units / values | Read | Write |
|-------|------|----------------|------|-------|
| `device_index` | integer | Opened dongle index (`-1` if unknown) | yes | no |
| `serial` | string | USB serial string | yes | no |
| `listen_address` | string | Configured listen address for IQ/HTTP | yes | no |
| `frequency` | integer | Hz, uint32, relative to `upconverter` | yes | yes |
| `actual_frequency` | integer | Hz, hardware center frequency | yes | no |
| `upconverter` | integer | Hz, upconverter offset (`0` = none) | yes | yes |
| `sample_rate` | integer | Hz, positive uint32 | yes | yes |
| `gain` | integer | Tenths of a dB (`297` = 29.7 dB) | yes | yes |
| `gain_mode` | string | `"auto"` or `"manual"` (also `0`/`1`/bool) | yes | yes |
| `digital_agc` | boolean | RTL2832 digital AGC (`true`/`false`, `0`/`1`, `"on"`/`"off"`) | yes | yes |
| `direct_sampling` | integer | `0` off, `1` I-ADC, `2` Q-ADC | yes | yes |
| `ppm` | integer | Frequency correction in ppm | yes | yes |
| `bias_tee` | boolean | `true`/`false` (`0`/`1`, `"on"`/`"off"`) | yes | yes |
| `kernel_init` | boolean | Configured startup kernel SDR init sequence | yes | no |
| `unix_iq_socket` | string | Unix RTL-TCP IQ socket path (empty = disabled) | yes | no |
| `digital_port` | integer | Digital bundle TCP port (`0` = disabled) | yes | no |
| `digital_socket` | string | Unix digital bundle socket path (empty = disabled) | yes | no |
| `clients` | integer | Connected rtl_tcp I/Q clients | yes | no |
| `max_clients` | integer | Configured client limit | yes | no |
| `control_port` | integer | Control + IQ port | yes | no |
| `readonly_port` | integer | Read-only IQ port (`0` = disabled) | yes | no |
| `http_port` | integer | HTTP API port (`0` = disabled) | yes | no |
| `tuner_type` | integer | `rtlsdr_tuner` enum (5 = R820T) | yes | no |
| `gains` | array of int | Supported tuner gains in tenths dB | yes | no |

### Examples

```bash
# Full settings
curl http://192.168.1.50:8090/api/settings

# Read one field
curl http://192.168.1.50:8090/api/frequency
# {"ok":true,"frequency":7100000}

# Patch multiple settings (frequency is relative to upconverter)
curl -X POST http://192.168.1.50:8090/api/settings \
  -H 'Content-Type: application/json' \
  -d '{"frequency":7100000,"upconverter":125000000,"sample_rate":2048000,
       "gain_mode":"manual","gain":297,"digital_agc":false,"ppm":0,"bias_tee":true}'

# Single field with {"value": ...}
curl -X POST http://192.168.1.50:8090/api/bias_tee \
  -H 'Content-Type: application/json' -d '{"value": true}'

# Change upconverter live; hardware retunes to keep relative frequency
curl -X POST http://192.168.1.50:8090/api/upconverter \
  -H 'Content-Type: application/json' -d '{"value": 125000000}'
```

### SSE and WebSocket

- `GET /api/events`: up to 16 subscribers; initial snapshot then `event:
  settings` frames whenever settings or client count changes; `: ping`
  keepalive every 15 seconds. `curl -N http://host:8090/api/events`
- `GET /api/ws`: WebSocket upgrade, up to 16 clients; sends current full
  settings on connect, accepts full/partial JSON settings frames, broadcasts
  updated settings to all SSE/WebSocket subscribers, and sends ping frames every
  15 seconds.

Example WebSocket payload:

```json
{"frequency": 7100000, "bias_tee": true, "direct_sampling": 2}
```

### Errors

`400` invalid JSON/value, `404` unknown path, `405` method not allowed, `413`
payload too large, `500` device rejected setting, `503` too many SSE/WebSocket
subscribers.

## Example systemd service

```ini
[Unit]
Description=RTL-SDR TCP Server
Wants=network-online.target
After=network-online.target

[Service]
ExecStartPre=-/bin/echo 0 > /sys/module/usbcore/parameters/usbfs_memory_mb
ExecStartPre=/bin/sleep 2
ExecStart=/usr/local/bin/rtl_tcp -C /etc/rtl_tcp.conf
Restart=always
RestartSec=2

[Install]
WantedBy=multi-user.target
```

The `usbfs_memory_mb` write raises the USBFS buffer limit on the host; it is
needed when using large `-L` transfer buffers. For multiple dongles, see the
sentinel systemd unit in [`docs/rtl_tcp_sentinel.md`](rtl_tcp_sentinel.md).

## Docker Compose example

Use the ready-to-run folder
[`contrib/compose/rtl_tcp/`](../contrib/compose/rtl_tcp/), which contains
`docker-compose.yml` and `rtl_tcp.conf`. Edit `device`, frequency, upconverter,
gain and ports in `rtl_tcp.conf` for your station. Mount the config in the
container and expose the control/read-only IQ ports and web port:

```yaml
services:
  rtl-tcp:
    image: ghcr.io/gbozo/rtl-sdr:latest
    container_name: rtl-tcp
    restart: always
    devices:
      - /dev/bus/usb:/dev/bus/usb
    volumes:
      - ./rtl_tcp.conf:/etc/rtl_tcp.conf:ro
    ports:
      - "1234:1234/tcp" # control + IQ
      - "1235:1235/tcp" # read-only IQ
      - "8090:8090/tcp" # web control / API / health
    command: ["rtl_tcp", "-C", "/etc/rtl_tcp.conf"]
    healthcheck:
      test: ["CMD", "curl", "-fsS", "http://127.0.0.1:8090/health"]
      interval: 30s
      timeout: 5s
      retries: 3
      start_period: 15s
```

Notes:

- `curl` is installed in the release runtime image, so the healthcheck can use
  `/health` directly. The healthcheck fails with `503` until init/capture are
  ready and if the dongle becomes unhealthy.
- If `-w 0` / `http_port = 0` disables the web port, remove or replace the
  healthcheck (there is no HTTP `/health` listener then).
- Older Compose implementations that only support Compose file format `2.0`
  do not recognize the `healthcheck:` key. Use a newer Compose implementation,
  probe `/health` from the host/cron/monitoring, or use the readiness-wait loop
  shown below in the dependent container.
- Mount the config `:ro` if you want it read-only; `rtl_tcp` does not write its
  config file. Use the sentinel if you want **Save to config** support.
- Ready-to-use files are provided in
  [`contrib/compose/rtl_tcp/`](../contrib/compose/rtl_tcp/) and, for running
  PA3FWM WebSDR in the same container image, in
  [`contrib/compose/rtl_tcp-websdr/`](../contrib/compose/rtl_tcp-websdr/). A
  beginner-friendly walkthrough is in
  [`docs/docker_compose.md`](docker_compose.md).

Run:

```bash
docker compose up -d
docker compose logs -f rtl-tcp
curl http://127.0.0.1:8090/health
docker compose down
```

### Waiting for rtl_tcp from another container (old Compose)

If your Compose version does not support healthchecks/conditions, wait in the
consumer container instead:

```yaml
  consumer:
    depends_on:
      - rtl-tcp
    command: >
      sh -c "until wget -qO- http://rtl-tcp:8090/health >/dev/null 2>&1; do
      sleep 2; done; exec your-app"
```

Or with curl/readiness check appropriate to the consumer image, or start
`rtl-tcp` with systemd and use `After=rtl-tcp.service`.

### WebSDR / SDR client use

Point any rtl_tcp-compatible client (SDR#, GQRX, SDR++, gr-osmosdr, WebSDR
receivers with an rtl_tcp network source, etc.) at `<server-ip>:1234`. Use the
read-only port `1235` for display-only consumers that must not retune the
shared dongle. WebSDR (PA3FWM) can connect its rtl_tcp source to the host/port
shown above; each receiver sharing the port shares the same physical tuner
unless you run separate dongles (use `rtl_tcp_sentinel` for that).

## Old Linux distributions: run in Docker

You do not need to upgrade an old host distribution to run current
`rtl_tcp` binaries. The release container image brings its own userland and
libraries while using the host kernel and USB devices.

For an old Ubuntu 16.04 host, for example:

1. Install Docker Engine and Docker Compose using Docker's instructions for
   that release.
2. Create `rtl_tcp.conf` and `docker-compose.yml` as above.
3. Run `docker compose up -d`.
4. Make sure `/dev/bus/usb` is passed through with `devices:` and set
   `echo 0 | sudo tee /sys/module/usbcore/parameters/usbfs_memory_mb` on the
   host if using large USB buffers.

This project's container images have been run on an Ubuntu 16 host with Docker,
avoiding old host glibc/library mismatches. The same approach works on other
old distributions with a Docker-capable kernel and USB passthrough.

## Notes and troubleshooting

- **Device busy / permissions:** install the udev rules (`rtl-sdr.rules`) or run
  with permissions for `/dev/bus/usb`. Only one process can open a given dongle
  at a time.
- **No websdr/API web page:** check `-w` is not `0`, the listen address is
  reachable, and the port is not already in use. If `-S` is used, check the
  Unix socket path and permissions.
- **Health stays `503`:** the API is up but the dongle/capture is not ready. Check
  the service log for `Failed to open`, `USB capture stopped`, or `WARNING`
  messages from `librtlsdr`. Unplugging sets health unhealthy; restart the
  process or sentinel to reopen the dongle after replug.
- **Upconverter math:** all tune requests are relative to `-u`; use
  `/api/actual_frequency` (or the web readout) to see the physical LO. Example:
  `-u 125M -f 1M` → actual `126M`.
- **Large buffers:** `-L 262144` can require raising
  `/sys/module/usbcore/parameters/usbfs_memory_mb`.
- **Multiple dongles:** use `rtl_tcp_sentinel` from
  [`docs/rtl_tcp_sentinel.md`](rtl_tcp_sentinel.md) to supervise one child per
  dongle with one web control, health aggregation, save/reload, and per-child
  Unix control sockets.
- **Security:** `rtl_tcp` has no TLS or authentication on TCP listeners. Bind
  IQ/HTTP/digital TCP listeners to `127.0.0.1` or expose only on a
  trusted/protected network. Unix-domain sockets (`-S`, `-U`,
  `--digital-socket`) are local-only and created with mode `0660`; restrict
  directory access accordingly.
- **Digital server compatibility:** format 0 requires a capture rate that is an
  exact multiple of 24 kHz (e.g. `-s 2.4M`); `2.048M` is rejected with a
  structured protocol error. CPU cost scales with subscribed channels; tests
  are synthetic correctness tests, not measured real-time capacity claims.
