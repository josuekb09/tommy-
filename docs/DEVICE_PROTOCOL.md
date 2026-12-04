# Device protocol (v1): the site and the Tommy device

How the web app sends the meeting programme to the Tommy device (ESP32-S3, touchscreen, LED ring) and how the device sends timed results back. The schemas are in [src/device/protocol.ts](../src/device/protocol.ts); this document is the normative description for the site and the firmware.

## Principles

- **The device times on its own.** It runs the same timing engine (a C++ port of `src/engine/timing`, checked against `test-vectors/timing.json`). The site never sends "show green": it sends thresholds, and the device derives the signal from its own clock.
- **During a speech, the device never depends on the network.** The programme and every action log are in flash. Results wait in flash until the site acknowledges them.
- **The action log is the source of truth**, on the device as on the site. A result carries the full log, and the site replays it.

## Transport

MQTT 3.1.1 through a cloud broker: EMQX Cloud Serverless (current) or HiveMQ Cloud.

| Side | Connection |
|---|---|
| Site | WebSocket `wss://<host>:8084/mqtt` for EMQX (`*.emqxsl.com`), `:8884/mqtt` for HiveMQ (`brokerUrl`), client in [src/cloud/mqtt.ts](../src/cloud/mqtt.ts) (no dependency) |
| Device | MQTT over TLS, port 8883 |

All messages are UTF-8 JSON. QoS 0 is used everywhere: delivery is made reliable by retained messages, acknowledgements and retries, described below.

## Topics

`<id>` is the device id (`[A-Za-z0-9_-]{1,32}`).

| Topic | Direction | Retained | Content |
|---|---|---|---|
| `tommy/pair/<code>` | device → site | yes | pairing announcement |
| `tommy/<id>/meeting` | site → device | **yes** | the programme |
| `tommy/<id>/cmd` | site → device | no | commands `{ v: 1, cmd, val?, tok }` |
| `tommy/<id>/event` | device → site | no | `meeting_loaded`, `error`, `paired`, `pairFailed` |
| `tommy/<id>/result` | device → site | no | one finished speech |
| `tommy/<id>/status` | device → site | yes (last will) | `"online"` / `"offline"` |

## Pairing

1. The device shows a 6-digit code and publishes, retained, on `tommy/pair/<code>`: `{ "id": "tommy-01", "name"?: "Tommy", "place"?: "...", "fw"?: "1.0.0" }`.
2. The Timer types the code on the site. The site reads the announcement, makes a random 32-character token (`newToken()`) and publishes on `tommy/<id>/cmd`: `{ "v": 1, "cmd": "pair", "val": { "code", "token", "name": "Chrome on Windows" }, "tok": token }`.
3. If the code is the one on its screen, the device stores the token and answers on `tommy/<id>/event` with `{ "ev": "paired", "token" }`. Otherwise it answers `{ "ev": "pairFailed", "token" }`. It then clears the retained announcement by publishing an empty retained payload.
4. The site stores `{ id, name, token, place?, pairedAt }` in localStorage. The broker login (host, username, password) is also typed by the Timer on the Device page and kept in localStorage.

A device can be paired with several browsers. Each one has its own token. `{ "cmd": "unpair" }` with a valid token forgets that token.

## The programme (`tommy/<id>/meeting`, retained)

```json
{
  "v": 1, "type": "meeting", "meetingId": "…", "rev": 3, "sentAt": 1760000000000,
  "tok": "<device token>", "title": "Pinelands Toastmasters Club", "contest": false,
  "items": [
    { "id": "…", "seg": "prepared_speeches", "role": "Speaker", "person": "May Khine Kyaw",
      "label": "Speech", "range": "5:00 to 7:00",
      "p": { "green": 300, "amber": 360, "red": 420, "grace": 30, "dq": false } }
  ],
  "tableTopics": { "p": { "green": 60, "amber": 90, "red": 120, "grace": 0, "dq": false } }
}
```

- **Only timed items** (`isTimed`), in agenda order. Agenda-only lines are not sent.
- **`p` is a resolved `TimingProfile`** in whole seconds, with short keys: `grace` = `graceSeconds`, `dq` = `disqualifyEnabled`. The optional keys `graceUnder`, `redOnly: true`, `redAt: "exceed"` and `overtime: "never"` appear only when they differ from the default. The site resolves `p` with `resolveProfile(definitionOf(item.timing, item.profileId, clubProfiles), rules)`, the same formula as `repo.meetings.applyClubRules`, so the device and the site time with identical thresholds.
- **`seg`** is the segment kind. **`label`** says what is timed without any name ("Speech", "Evaluation", "Table Topics"). **`range`** is the human form of the window.
- **`tableTopics`** is present when the meeting has a Table Topics segment. It gives the timing for speakers added on the device.
- **Contest mode** (`contest: true`): `person` may be sent for the Timer's rear screen, but **the front screen never shows a name** (rule 3 of [SIGNAL_OUTPUT.md](SIGNAL_OUTPUT.md)). `label` and `range` never contain names.
- **Size:** at most 16 KiB of UTF-8 JSON and 80 items. The site refuses to send anything bigger and says why (`encodeProgramme`). A typical meeting is 1 to 7 KB.

### Revisions and the retained rule

- The site publishes the programme **retained**. A device that is offline gets it as soon as it connects. The site shows: "Tommy is offline: the programme is waiting and will load as soon as it connects."
- `rev` grows by 1 for every send to the same device. The site keeps the last rev per device in localStorage.
- On receiving a programme, the device checks, in this order:
  1. `v` is 1, else error `bad_version`;
  2. `tok` is one of its paired tokens, else error `bad_token`;
  3. the JSON matches the schema and fits in 16 KiB, else error `invalid` or `too_big`;
  4. `rev` and `meetingId`: if they equal the stored ones, nothing is reloaded, but `meeting_loaded` is sent again, because a reconnecting device re-receives the retained copy. If it is a lower rev for the same meeting, error `stale_rev`.
- **While a speech is running, the device never swaps the programme.** It keeps the new one and applies it after Stop. Items already timed keep their recorded logs.
- To withdraw a programme (unpair, or the meeting is deleted), the site publishes an empty retained payload on `tommy/<id>/meeting`.
- **The retained copy lives only until the device has it.** As soon as the site receives `meeting_loaded` with the `meetingId` and `rev` it sent, it publishes an empty retained payload on `tommy/<id>/meeting`. The names and the token therefore stay on the broker only until the device connects. The pending `meetingId` and `rev` are kept in localStorage, so a `meeting_loaded` that arrives after the site was reloaded still clears it. A `meeting_loaded` for another rev clears nothing. The device ignores an empty payload on this topic: it keeps the programme stored in flash.

### Acknowledgement

After storing the programme in flash (`/meeting.json`), the device publishes on `tommy/<id>/event`: `{ "ev": "meeting_loaded", "meetingId", "rev" }`. The site waits at most **10 s** for the matching `meetingId` and `rev`:

- received: "Loaded on Tommy ✓ (rev N)";
- not received, device `status` is `offline`: "Tommy is offline: the programme is waiting and will load as soon as it connects";
- not received, device online: a clear message that Tommy did not answer, with a Retry button.

Errors: `{ "ev": "error", "code", "message"?, "meetingId"?, "rev"? }` with `code` among `bad_version`, `bad_token`, `invalid`, `too_big`, `stale_rev`.

## Results (`tommy/<id>/result`)

One message each time a speech is stopped:

```json
{ "v": 1, "type": "result", "meetingId": "…", "itemId": "…",
  "actions": [ { "type": "start", "at": 1760000000000 }, { "type": "stop", "at": 1760000380000 } ],
  "elapsedMs": 380000, "signalReached": "amber", "seq": 12, "clock": "epoch" }
```

- `actions` is the item's whole action log, using the same `TimingAction` types as the site (`start`, `pause`, `resume`, `stop`, `reset`, `offset`, `edit`, `undo`).
- `clock`: `"epoch"` (the default) means every `at` is Unix time in ms, because the device has SNTP time. `"device"` means `at` counts from an arbitrary device origin, because there was no SNTP yet. The site then shifts the whole log so that it ends when the result arrived. **Durations are exact either way**; only the wall-clock start time is approximate.
- `seq` counts up on the device for each result it sends. The site keeps one copy of each `itemId` + `seq`, so a resent result is harmless.
- The site rebuilds the record with `recordFromResult`. The log must replay with no invalid action, never go back in time, and end stopped; otherwise the result is refused and logged, and nothing is written. Elapsed time and `signalReached` are derived again with the site's profile. If they differ from the device's figures, the log wins and the difference is logged.
- The record is saved through the repository in one IndexedDB transaction, as for the site's own timer.
- **Acknowledgement:** after saving, the site publishes `{ "v": 1, "cmd": "result_ack", "val": { "meetingId", "itemId", "seq" }, "tok" }` on `tommy/<id>/cmd`. Until then, the device keeps the result in its flash queue and resends it at every reconnection.

## Status

On connecting, the device sets its last will to `"offline"`, retained, on `tommy/<id>/status`, then publishes `"online"`, retained. The site subscribes to know whether a programme will load now or later.

## Commands (`tommy/<id>/cmd`)

`{ "v": 1, "cmd", "val"?, "tok" }`. The device ignores any command whose `tok` is not one of its paired tokens.

| `cmd` | `val` | Effect |
|---|---|---|
| `pair` | `{ code, token, name }` | pairing (see above) |
| `unpair` | none | forget this token |
| `ping` | none | answers `{ "ev": "pong" }` |
| `result_ack` | `{ meetingId, itemId, seq }` | remove that result from the flash queue |
| `agenda_ack` | `{ meetingId, seq }` | remove that agenda change from the outbox |

## Agenda changes made on Tommy (`tommy/<id>/event`)

On the device, the Timer can skip an absent speaker, move a speaker one place later, or add a Table Topics guest ("+ Guest"). Each change is applied on the device at once and sent as an event:

`{ "ev": "agenda", meetingId, seq, op: "skip" | "move" | "guest", itemId, after?, name? }`

- `skip`: the item is marked `skipped` in the meeting. It cannot be timed on Tommy, and the report says "Skipped on Tommy".
- `move`: the item goes right after `after` in its segment (`null` = first).
- `guest`: a new Table Topics item with id `itemId`, name `name` ("Guest 1", …), and the meeting's Table Topics timing.

`seq` shares the counter of results. The device keeps each change in an outbox and resends it on every reconnect until the site answers `agenda_ack`. Applying a change is idempotent, so a resent change does nothing more. A new rev of the same meeting does not undo the changes: the device re-applies them until the site's programme includes them.

## QR codes

Both are links to the site, so any phone camera opens them.

- **Pairing:** `https://<site>/#/pair?code=<6 digits>&id=<device id>`. The site pairs by itself once connected, and refuses a code announced by another device id. Typing the code stays available.
- **Results**, for a phone without a broker connection: `https://<site>/#/import?d=<data>&p=<i>-<n>&k=<key>`.
  - `data` is the compact JSON `{ v: 1, i: deviceId, m: meetingId, r: [[itemId, seq, clock (1 epoch, 0 device), signal letter, [[action letter, at, ms?, reason?], …]], …] }`. The first `at` is absolute and the next ones are gaps.
  - It is compressed with raw deflate and encoded as base64url. It is split into parts of at most 200 characters, numbered `p=i-n`.
  - `k` is FNV-1a (32 bits, base 36) of the whole data, which checks the joined parts.
  - The site stores the parts until it has them all, then imports each result exactly as a broker result (deduplicated) and opens the report.
- Golden vector: the firmware test `test_comfort` prints `QR_SAMPLE`, and `src/device/qr-links.test.ts` decodes the same link.

## By cable (plan B without internet)

The site's "Send by cable" button (Web Serial, Chrome and Edge only; hidden elsewhere) writes the same programme JSON as one line, at 115200 baud. The device checks it exactly as over the broker (`v`, `tok`, `rev`) and writes back the same `meeting_loaded` or `error` event as one line. Other lines (boot logs) are ignored.

## Connection lights

Only when no speech is being timed: blue breathing while the device is online and waits for a programme, and one white turn (3 s) when a programme arrives. The site shows the same state in words on the Meeting screen.

## Versioning

Every message has `v: 1`. A new incompatible format gets `v: 2`, and each side refuses a version it does not know. On the device, that refusal is error `bad_version`. New optional fields can be added within v1, and both sides must ignore fields they do not know.

## Offline behaviour

| Situation | Behaviour |
|---|---|
| Device offline when the Timer sends | Retained programme, delivered on connection; the site says so |
| Network lost during a speech | Nothing changes: timing, signals and logs are local |
| Network lost at Stop | Result queued in flash, resent until `result_ack` |
| Device restarts during a speech | The log is in flash after every action; the exact time is recovered |
| Device starts without a network | Loads the last programme from `/meeting.json` |
| Site offline | Results wait on the device; the site's own timer still works offline |

## Security

- **TLS everywhere:** `wss://` for the site (EMQX 8084, HiveMQ 8884), TLS port 8883 for the device, which checks the broker against the roots in `firmware/include/broker_ca.h` (never `setInsecure()`). The CSP allows only `wss://*.emqxsl.com:8084` and `wss://*.hivemq.cloud:8884` besides the site itself.
- **No password in the code.** The site's broker login is typed by the Timer and kept in localStorage. The firmware's broker credentials are in `firmware/include/secrets.h`, which git ignores; `secrets.example.h` is committed instead.
- **Token per browser:** 128 random bits, required on every command and programme.
- **Limits:** the token stops someone who only knows the device id, but anyone holding the broker login can read retained programmes, including the token and the names. **The broker login is the real boundary.** Give each club its own broker or credentials (one login for the site, one for the device), with topic permissions limited to `tommy/#`.
- **Privacy:** member names cross the broker. Send only what the device shows: no phone numbers, emails or notes. The site clears the retained programme as soon as the device confirms `meeting_loaded`; a programme still waiting for an offline device can be withdrawn with an empty retained payload.
