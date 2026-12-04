import type { ClubRules, Meeting, ProfileDefinition } from "../domain"
import { command, topicsFor, type PairedDevice } from "../cloud/devices"
import {
  deviceEventSchema,
  encodeProgramme,
  programmeFromMeeting,
  resultSchema,
  shouldAcknowledge,
  type AgendaEvent,
  type DeviceEvent,
  type DeviceResult,
  type ImportOutcome,
} from "./protocol"
import type { KeyValue, Router } from "./transport"

/**
 * The site's side of the device link (docs/DEVICE_PROTOCOL.md): sends the
 * programme, waits for meeting_loaded, clears the retained copy once it is
 * loaded, and saves each result through the repository before acknowledging it.
 */

export type SendState =
  | { kind: "idle" }
  | { kind: "sending"; meetingId: string; rev: number }
  | { kind: "loaded"; meetingId: string; rev: number }
  /** Tommy is offline: the retained programme waits on the broker. */
  | { kind: "waiting"; meetingId: string; rev: number }
  | { kind: "failed"; reason: string; meetingId?: string; rev?: number }

export type DeviceStatus = "online" | "offline" | "unknown"

export const ACK_TIMEOUT_MS = 10_000

export const errorText: Record<string, string> = {
  bad_version: "Tommy needs a firmware update to read this programme.",
  bad_token: "Tommy does not recognise this browser any more. Pair it again on the Device page.",
  invalid: "Tommy could not read the programme.",
  too_big: "The programme is too big for Tommy. Remove some agenda items.",
  stale_rev: "Tommy already has a newer version of this programme.",
}

type Ref = { meetingId: string; rev: number }
type SendInput = { meeting: Meeting; rules: ClubRules; clubProfiles?: Record<string, ProfileDefinition>; title?: string }
/** Kept across reloads, so a late meeting_loaded still clears the retained programme. */
type Saved = { rev: number; loaded?: Ref; pending?: Ref }

export type LinkDeps = {
  router: Router
  device: PairedDevice
  /** Where the last rev and the last acknowledged programme are kept (localStorage in the app). */
  store: KeyValue
  now: () => number
  /** Saves one result (repo.records.importDeviceResult in the app). */
  importResult: (result: DeviceResult, deviceId: string, receivedAt: number) => Promise<ImportOutcome>
  /** Told about every result once it has been handled. */
  onResult?: (outcome: ImportOutcome, result: DeviceResult) => void
  /** Applies a change made on Tommy (repo.meetings.applyDeviceAgenda in the app). True once applied. */
  applyAgenda?: (event: AgendaEvent) => Promise<boolean>
  ackTimeoutMs?: number
}

export class DeviceLink {
  sendState: SendState = { kind: "idle" }
  deviceStatus: DeviceStatus = "unknown"
  private inFlight?: { meetingId: string; rev: number }
  private timer?: ReturnType<typeof setTimeout>
  private offs: (() => void)[] = []
  private listeners = new Set<() => void>()
  private resultListeners = new Set<(outcome: ImportOutcome, result: DeviceResult) => void>()
  private topics: ReturnType<typeof topicsFor>

  constructor(private deps: LinkDeps) {
    this.topics = topicsFor(deps.device.id)
    const { loaded, pending } = this.saved()
    if (loaded) this.sendState = { kind: "loaded", ...loaded }
    if (pending) {
      this.inFlight = pending
      this.sendState = { kind: "sending", ...pending }
    }
  }

  start() {
    const { router } = this.deps
    this.offs.push(
      router.listen(this.topics.status, (_, payload) => {
        const text = new TextDecoder().decode(payload)
        this.deviceStatus = text === "online" ? "online" : text === "offline" ? "offline" : "unknown"
        this.changed()
      }),
      router.listen(this.topics.event, (_, payload) => this.onEvent(payload)),
      router.listen(this.topics.result, (_, payload) => void this.onResult(payload)),
    )
    if (this.inFlight) this.armTimer(this.inFlight)
  }

  close() {
    clearTimeout(this.timer)
    this.offs.forEach(off => off())
    this.offs = []
  }

  /** Told about every result once it has been handled, like deps.onResult. */
  listenResults(listener: (outcome: ImportOutcome, result: DeviceResult) => void) {
    this.resultListeners.add(listener)
    return () => void this.resultListeners.delete(listener)
  }

  subscribe(listener: () => void) {
    this.listeners.add(listener)
    return () => void this.listeners.delete(listener)
  }

  /** The programme JSON with the next rev (the rev is kept), or why it cannot be sent. */
  prepare(input: SendInput): { ok: true; json: string; meetingId: string; rev: number } | { ok: false; reason: string } {
    const { device, store, now } = this.deps
    const rev = this.saved().rev + 1
    const programme = programmeFromMeeting(input.meeting, input.rules, rev, {
      token: device.token,
      sentAt: now(),
      clubProfiles: input.clubProfiles,
      title: input.title,
    })
    if (!programme.items.length) return { ok: false, reason: "Nothing on this agenda is timed yet, so there is nothing to send." }
    const encoded = encodeProgramme(programme)
    if (!encoded.ok) return encoded
    store.setItem(this.key(), JSON.stringify({ ...this.saved(), rev } satisfies Saved))
    return { ok: true, json: encoded.json, meetingId: input.meeting.id, rev }
  }

  /** Sent by cable (Web Serial) instead of the broker: the outcome, in the same words as for the broker. */
  cableOutcome(outcome: { ok: true; meetingId: string; rev: number } | { ok: false; reason: string; meetingId?: string; rev?: number }): SendState {
    if (!outcome.ok) return this.set({ kind: "failed", reason: outcome.reason, meetingId: outcome.meetingId, rev: outcome.rev })
    const loaded = { meetingId: outcome.meetingId, rev: outcome.rev }
    this.deps.store.setItem(this.key(), JSON.stringify({ ...this.saved(), loaded } satisfies Saved))
    return this.set({ kind: "loaded", ...loaded })
  }

  /** Publishes the programme (retained) with the next rev and waits up to 10 s for meeting_loaded. */
  sendMeeting(input: SendInput): SendState {
    const { router, store } = this.deps
    const prepared = this.prepare(input)
    if (!prepared.ok) return this.set({ kind: "failed", reason: prepared.reason })
    const { meetingId, rev } = prepared
    const encoded = prepared
    if (router.status !== "connected" || !router.publish(this.topics.meeting, encoded.json, true))
      return this.set({ kind: "failed", reason: "Not connected to the broker. Check the connection on the Device page." })
    this.inFlight = { meetingId, rev }
    store.setItem(this.key(), JSON.stringify({ ...this.saved(), rev, pending: this.inFlight } satisfies Saved))
    this.armTimer(this.inFlight)
    return this.set({ kind: "sending", meetingId, rev })
  }

  private armTimer({ meetingId, rev }: Ref) {
    clearTimeout(this.timer)
    this.timer = setTimeout(() => this.timedOut(meetingId, rev), this.deps.ackTimeoutMs ?? ACK_TIMEOUT_MS)
  }

  private settle(flight: Ref, loaded: boolean) {
    this.inFlight = undefined
    clearTimeout(this.timer)
    // Loaded into flash, or refused: either way the names and the token need not stay on the broker.
    this.deps.router.publish(this.topics.meeting, "", true)
    const { pending: _pending, ...rest } = this.saved()
    void _pending
    this.deps.store.setItem(this.key(), JSON.stringify({ ...rest, ...(loaded && { loaded: flight }) } satisfies Saved))
  }

  private timedOut(meetingId: string, rev: number) {
    if (this.sendState.kind !== "sending" || this.sendState.rev !== rev) return
    // Keep listening: a late meeting_loaded still turns this into "loaded".
    if (this.deviceStatus === "offline") this.set({ kind: "waiting", meetingId, rev })
    else this.set({ kind: "failed", meetingId, rev, reason: "Tommy did not answer within 10 s. Check that it is on and connected, then send again." })
  }

  private onEvent(payload: Uint8Array) {
    let event: DeviceEvent
    try {
      const parsed = deviceEventSchema.safeParse(JSON.parse(new TextDecoder().decode(payload)))
      if (!parsed.success) return
      event = parsed.data
    } catch {
      return
    }
    if (event.ev === "agenda") return void this.onAgenda(event)
    const flight = this.inFlight
    if (!flight) return
    if (event.ev === "meeting_loaded" && event.meetingId === flight.meetingId && event.rev === flight.rev) {
      this.settle(flight, true)
      this.set({ kind: "loaded", ...flight })
    } else if (
      event.ev === "error" &&
      (event.rev === undefined || event.rev === flight.rev) &&
      (event.meetingId === undefined || event.meetingId === flight.meetingId)
    ) {
      this.settle(flight, false)
      this.set({ kind: "failed", ...flight, reason: errorText[event.code] ?? `Tommy refused the programme (${event.code}).` })
    }
  }

  /** A change made on Tommy: applied to the meeting, then acknowledged so Tommy stops resending it. */
  private async onAgenda(event: AgendaEvent) {
    const { applyAgenda, router, device } = this.deps
    if (!applyAgenda || !(await applyAgenda(event))) return
    router.publish(this.topics.cmd, command(device.token, "agenda_ack", { meetingId: event.meetingId, seq: event.seq }))
    this.changed()
  }

  private async onResult(payload: Uint8Array) {
    let result: DeviceResult
    try {
      const parsed = resultSchema.safeParse(JSON.parse(new TextDecoder().decode(payload)))
      if (!parsed.success) return
      result = parsed.data
    } catch {
      return
    }
    const { device, router, now } = this.deps
    const outcome = await this.deps.importResult(result, device.id, now())
    if (shouldAcknowledge(outcome))
      router.publish(this.topics.cmd, command(device.token, "result_ack", { meetingId: result.meetingId, itemId: result.itemId, seq: result.seq }))
    this.deps.onResult?.(outcome, result)
    this.resultListeners.forEach(listener => listener(outcome, result))
  }

  private set(state: SendState): SendState {
    this.sendState = state
    this.changed()
    return state
  }

  private changed() {
    this.listeners.forEach(listener => listener())
  }

  private key() {
    return `tommy.cloud.link.${this.deps.device.id}`
  }

  private saved(): Saved {
    try {
      const parsed = JSON.parse(this.deps.store.getItem(this.key()) ?? "") as Saved
      return {
        rev: Number.isInteger(parsed.rev) ? parsed.rev : 0,
        ...(parsed.loaded && { loaded: parsed.loaded }),
        ...(parsed.pending && { pending: parsed.pending }),
      }
    } catch {
      return { rev: 0 }
    }
  }
}

/**
 * Tommy's connection light in words (DEVICE_PROTOCOL.md, "Connection lights"):
 * the same state the LED ring shows before the meeting.
 */
export function lightText(deviceStatus: DeviceStatus, state: SendState): string | undefined {
  if (deviceStatus !== "online") return undefined
  return state.kind === "loaded" ? "Programme received (white light on Tommy)" : "Tommy is waiting for the programme (blue light)"
}

/** The send state in the words the Meeting screen shows. */
export function sendStateText(state: SendState): string {
  switch (state.kind) {
    case "idle":
      return "Not sent yet"
    case "sending":
      return "Sending…"
    case "loaded":
      return `Loaded on Tommy ✓ (rev ${state.rev})`
    case "waiting":
      return "Tommy is offline: the programme is waiting and will load as soon as it connects"
    case "failed":
      return state.reason
  }
}
