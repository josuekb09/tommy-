import type { Signal, TimingAction, TimingProfile } from "../domain"
import { applyAction, elapsedAt, nextSignal, replay, signalAt, stateOf, type Clock } from "../engine/timing"
import { rangeLabel } from "../engine/profiles"
import { pairLink, resultsLinks } from "./qr-links"
import { topicsFor, pairTopic } from "../cloud/devices"
import {
  MAX_PROGRAMME_BYTES,
  PROTOCOL_VERSION,
  fromShortProfile,
  programmeSchema,
  type AgendaEvent,
  type DeviceEvent,
  type DeviceResult,
  type Programme,
  type ProgrammeItem,
} from "./protocol"
import type { KeyValue, Router } from "./transport"

/**
 * A Tommy device in software: the device side of docs/DEVICE_PROTOCOL.md,
 * timing with the same engine as the site. The #/simulator page and the tests
 * drive it; the firmware implements the same behaviour in C++.
 */

type Flash = {
  tokens: string[]
  /** The programme in use, and one received during a speech, applied after Stop. */
  programme?: Programme
  pending?: Programme
  logs: Record<string, TimingAction[]>
  seq: number
  /** Results sent but not yet acknowledged with result_ack. */
  queue: DeviceResult[]
  code?: string
  /** Changes made on Tommy to the current meeting (re-applied to a new rev), and those not yet acknowledged with agenda_ack. */
  ops: AgendaEvent[]
  outbox: AgendaEvent[]
  /** The last result of each item, for the results QR code. */
  last: Record<string, DeviceResult>
  /** Rehearsal mode (no programme): the chosen range. */
  rehearsal?: RehearsalPreset
}

export type SimInput = "start" | "stop" | "offset" | "undo"
export type SimItemView = ProgrammeItem & {
  status: "idle" | "running" | "paused" | "stopped"
  elapsedMs: number
  signal: Signal
  skipped: boolean
  /** Timer's screen only: "amber in 0:20". */
  next?: { signal: Signal; inMs: number }
}

/** Connection light on the LED ring, before the meeting only (never during a speech). */
export type ConnectionLight = "off" | "waiting" | "received"

/** Rehearsal mode without a programme: free timing with a preset range. */
export type RehearsalPreset = "1-2" | "2-3" | "5-7"
export const rehearsalPresets: Record<RehearsalPreset, { label: string; green: number; amber: number; red: number }> = {
  "1-2": { label: "1 to 2 min", green: 60, amber: 90, red: 120 },
  "2-3": { label: "2 to 3 min", green: 120, amber: 150, red: 180 },
  "5-7": { label: "5 to 7 min", green: 300, amber: 360, red: 420 },
}
export const REHEARSAL_ID = "rehearsal"

/** How long the white "programme received" light turns after a programme arrives. */
export const RECEIVED_LIGHT_MS = 3_000
/** The LED test of the "Ready for tonight" check: green, amber, red, one second each. */
export const LED_TEST_STEP_MS = 1_000

const OFFSET_MS = 10_000
const dec = new TextDecoder()
const emptyFlash = (): Flash => ({ tokens: [], logs: {}, seq: 0, queue: [], ops: [], outbox: [], last: {} })

export class FakeDevice {
  private flash: Flash
  private listeners = new Set<() => void>()
  private offs: (() => void)[] = []
  selectedId?: string
  /** Grows on every change, so a screen knows when to redraw. */
  version = 0

  constructor(
    private deps: {
      router: Router
      id: string
      now: Clock
      /** Persistent memory, like the device's flash. */
      store: KeyValue
      random?: () => number
      name?: string
      /** The site the QR codes open, e.g. https://tommy-21n.pages.dev. */
      site?: string
    },
  ) {
    this.flash = this.load()
  }

  get id() {
    return this.deps.id
  }
  get topics() {
    return topicsFor(this.deps.id)
  }
  get tokens() {
    return this.flash.tokens
  }
  get programme() {
    return this.flash.programme
  }
  get pending() {
    return this.flash.pending
  }
  get queue() {
    return this.flash.queue
  }
  get code() {
    return this.flash.code
  }
  get outbox() {
    return this.flash.outbox
  }
  get rehearsal() {
    return this.flash.rehearsal
  }
  private receivedAt?: number
  private checkStartedAt?: number

  /** The pairing QR code: opens the site, which pairs by itself. */
  pairLink(): string | undefined {
    return this.flash.code ? pairLink(this.site(), this.flash.code, this.deps.id) : undefined
  }

  private site() {
    return this.deps.site ?? "https://tommy-21n.pages.dev"
  }

  /** Blue breathing while waiting for the programme, a white turn when it arrives, nothing during a speech. */
  connectionLight(online: boolean): ConnectionLight {
    if (this.busyItem()) return "off"
    if (this.receivedAt !== undefined && this.deps.now() - this.receivedAt < RECEIVED_LIGHT_MS) return "received"
    return online && !this.flash.programme ? "waiting" : "off"
  }

  /** The welcome screen once a programme is loaded: "Good evening · Pinelands · 3 speakers · Ready". */
  welcome(): string | undefined {
    const programme = this.flash.programme
    if (!programme) return undefined
    const speakers = programme.items.filter(item => item.role === "Speaker").length
    return `Good evening · ${programme.title} · ${speakers} ${speakers === 1 ? "speaker" : "speakers"} · Ready`
  }

  /** "Ready for tonight": a 3-second LED test (green, amber, red) and the state in words. Not during a speech. */
  startReadyCheck(): boolean {
    if (this.busyItem()) return false
    this.checkStartedAt = this.deps.now()
    this.changed()
    return true
  }

  readyCheck(online: boolean): { lines: string[]; led?: Signal } | undefined {
    if (this.checkStartedAt === undefined) return undefined
    const since = this.deps.now() - this.checkStartedAt
    const steps: Signal[] = ["green", "amber", "red"]
    const programme = this.flash.programme
    return {
      lines: [
        "Battery: mains power (simulator)",
        `Wi-Fi: ${online ? "connected" : "not connected"}`,
        programme ? `Programme: ${programme.title}, rev ${programme.rev}, ${programme.items.length} items` : "Programme: none yet",
      ],
      ...(since < steps.length * LED_TEST_STEP_MS && { led: steps[Math.floor(since / LED_TEST_STEP_MS)] }),
    }
  }

  /** Rehearsal: without a programme, a free timer with a preset range. Nothing is sent to the site. */
  startRehearsal(preset: RehearsalPreset): boolean {
    if (this.flash.programme || this.busyItem()) return false
    this.flash.rehearsal = preset
    delete this.flash.logs[REHEARSAL_ID]
    this.selectedId = REHEARSAL_ID
    this.save()
    this.changed()
    return true
  }

  /** The results QR code(s) for every speech timed in this meeting. */
  resultsLinks(): Promise<string[]> {
    const programme = this.flash.programme
    if (!programme) return Promise.resolve([])
    const results = programme.items.map(item => this.flash.last[item.id]).filter((r): r is DeviceResult => !!r && r.meetingId === programme.meetingId)
    return results.length ? resultsLinks(this.site(), this.deps.id, programme.meetingId, results) : Promise.resolve([])
  }

  /** Passes over a speaker who is absent. Only before they are timed. */
  skip(itemId: string): boolean {
    const item = this.flash.programme?.items.find(i => i.id === itemId)
    if (!item || this.flash.logs[itemId]?.length || this.isSkipped(itemId)) return false
    return this.record({ op: "skip", itemId })
  }

  /** Moves a speaker one place later in the queue. */
  moveLater(itemId: string): boolean {
    const items = this.flash.programme?.items ?? []
    const index = items.findIndex(i => i.id === itemId)
    if (index < 0 || index >= items.length - 1) return false
    return this.record({ op: "move", itemId, after: items[index + 1].id })
  }

  /** "+ Guest" for Table Topics: Guest 1, 2, 3… with the meeting's Table Topics timing. */
  addGuest(): string | undefined {
    const programme = this.flash.programme
    if (!programme?.tableTopics) return undefined
    const n = programme.items.filter(i => i.role === "TableTopicsSpeaker").length + 1
    const itemId = `tt-guest-${this.flash.seq + 1}`
    this.record({ op: "guest", itemId, name: `Guest ${n}` })
    this.selectedId = itemId
    this.changed()
    return itemId
  }

  private isSkipped(itemId: string) {
    return this.flash.ops.some(op => op.op === "skip" && op.itemId === itemId)
  }

  private record(change: Pick<AgendaEvent, "op" | "itemId" | "after" | "name">): boolean {
    const programme = this.flash.programme!
    const event: AgendaEvent = { ev: "agenda", meetingId: programme.meetingId, seq: ++this.flash.seq, ...change }
    this.applyOp(event)
    this.flash.ops.push(event)
    this.flash.outbox.push(event)
    this.deps.router.publish(this.topics.event, JSON.stringify(event))
    this.save()
    this.changed()
    return true
  }

  /** Applies one change to the programme in use. Idempotent, so it can be re-applied to a new rev. */
  private applyOp(event: AgendaEvent) {
    const programme = this.flash.programme!
    const items = programme.items
    if (event.op === "guest" && !items.some(i => i.id === event.itemId) && programme.tableTopics) {
      const p = programme.tableTopics.p
      items.push({
        id: event.itemId,
        seg: "table_topics",
        role: "TableTopicsSpeaker",
        person: event.name,
        label: "Table Topics",
        range: rangeLabel(fromShortProfile(p)),
        p,
      })
    } else if (event.op === "move") {
      const from = items.findIndex(i => i.id === event.itemId)
      if (from < 0) return
      const [moved] = items.splice(from, 1)
      const after = event.after === null ? -1 : items.findIndex(i => i.id === event.after)
      items.splice(event.after === null ? 0 : after < 0 ? items.length : after + 1, 0, moved)
    }
  }

  /** Subscribes, says it is online, and resends every result still waiting for result_ack. */
  start() {
    const { router } = this.deps
    this.offs.push(
      router.listen(this.topics.cmd, (_, payload) => this.onCommand(payload)),
      router.listen(this.topics.meeting, (_, payload) => this.onMeeting(payload)),
      router.onStatus(status => status === "connected" && this.online()),
    )
    if (router.status === "connected") this.online()
    if (!this.flash.tokens.length && !this.flash.code) this.newPairCode()
  }

  /** Going offline: what the broker publishes from the last will. */
  stop() {
    this.deps.router.publish(this.topics.status, "offline", true)
    this.offs.forEach(off => off())
    this.offs = []
  }

  subscribe(listener: () => void) {
    this.listeners.add(listener)
    return () => void this.listeners.delete(listener)
  }

  /** Shows a new 6-digit code and announces it (retained) on tommy/pair/<code>. */
  newPairCode(): string {
    const random = this.deps.random ?? Math.random
    if (this.flash.code) this.deps.router.publish(pairTopic(this.flash.code), "", true)
    const code = String(Math.floor(random() * 1_000_000)).padStart(6, "0")
    this.flash.code = code
    this.save()
    this.announce()
    this.changed()
    return code
  }

  /** The programme's items, or the rehearsal timer when there is no programme. */
  private programmeItems(): ProgrammeItem[] {
    if (this.flash.programme) return this.flash.programme.items
    const preset = this.flash.rehearsal && rehearsalPresets[this.flash.rehearsal]
    if (!preset) return []
    const p = { green: preset.green, amber: preset.amber, red: preset.red, grace: 30, dq: false }
    return [{ id: REHEARSAL_ID, seg: "other", role: "Other", label: "Rehearsal", range: rangeLabel(fromShortProfile(p)), p }]
  }

  items(): SimItemView[] {
    const now = this.deps.now()
    return this.programmeItems().map(item => {
      const log = this.flash.logs[item.id] ?? []
      const state = stateOf(log)
      const elapsedMs = elapsedAt(state, state.status === "running" ? now : (log.at(-1)?.at ?? now))
      const profile = fromShortProfile(item.p)
      const next = state.status === "running" ? nextSignal(elapsedMs, profile) : undefined
      return {
        ...item,
        status: state.status === "idle" ? "idle" : state.status,
        elapsedMs,
        signal: state.status === "idle" ? "none" : signalAt(elapsedMs, profile),
        skipped: this.isSkipped(item.id),
        ...(next && { next }),
      }
    })
  }

  /** The item being timed, if any: running or paused. */
  busyItem(): SimItemView | undefined {
    return this.items().find(item => item.status === "running" || item.status === "paused")
  }

  select(itemId: string) {
    this.selectedId = itemId
    this.changed()
  }

  /** One button on the device. Returns false when the action is not valid now (nothing is recorded). */
  press(input: SimInput): boolean {
    const item = this.programmeItems().find(i => i.id === this.selectedId)
    if (!item || this.isSkipped(item.id)) return false
    const busy = this.busyItem()
    if (busy && busy.id !== item.id) return false
    const at = this.deps.now()
    const log = this.flash.logs[item.id] ?? []
    const status = stateOf(log).status
    const action: TimingAction =
      input === "offset"
        ? { type: "offset", at, ms: OFFSET_MS }
        : input === "undo"
          ? { type: "undo", at }
          : input === "stop"
            ? { type: "stop", at }
            : status === "paused"
              ? { type: "resume", at }
              : { type: "start", at }
    if (!applyAction(replay(log), action)) return false
    const next = [...log, action]
    this.flash.logs[item.id] = next
    // Every change that leaves the speech stopped (Stop, or +10 s after Stop) sends a new result. Rehearsals send nothing.
    if (stateOf(next).status === "stopped" && item.id !== REHEARSAL_ID) this.finish(item, next)
    // A programme received during the speech is applied once nothing is being timed.
    if (this.flash.pending && !this.busyItem()) this.apply(this.flash.pending)
    this.save()
    this.changed()
    return true
  }

  private finish(item: ProgrammeItem, log: TimingAction[]) {
    const profile: TimingProfile = fromShortProfile(item.p)
    const state = stateOf(log)
    const elapsedMs = elapsedAt(state, log.at(-1)!.at)
    const result: DeviceResult = {
      v: PROTOCOL_VERSION,
      type: "result",
      meetingId: this.flash.programme!.meetingId,
      itemId: item.id,
      actions: log,
      elapsedMs,
      signalReached: signalAt(elapsedMs, profile),
      seq: ++this.flash.seq,
      clock: "epoch",
    }
    this.flash.queue.push(result)
    this.flash.last[item.id] = result
    this.deps.router.publish(this.topics.result, JSON.stringify(result))
  }

  private announce() {
    if (this.flash.code)
      this.deps.router.publish(
        pairTopic(this.flash.code),
        JSON.stringify({ id: this.deps.id, name: this.deps.name ?? `Tommy ${this.deps.id}`, fw: "sim-1" }),
        true,
      )
  }

  private online() {
    this.deps.router.publish(this.topics.status, "online", true)
    this.announce()
    for (const result of this.flash.queue) this.deps.router.publish(this.topics.result, JSON.stringify(result))
    for (const event of this.flash.outbox) this.deps.router.publish(this.topics.event, JSON.stringify(event))
  }

  private event(event: DeviceEvent) {
    this.deps.router.publish(this.topics.event, JSON.stringify(event))
  }

  private onMeeting(payload: Uint8Array) {
    if (!payload.length) return // the site cleared the retained copy
    let raw: Record<string, unknown>
    try {
      raw = JSON.parse(dec.decode(payload)) as Record<string, unknown>
    } catch {
      return this.event({ ev: "error", code: "invalid", message: "Not JSON" })
    }
    const ref = {
      ...(typeof raw.meetingId === "string" && { meetingId: raw.meetingId }),
      ...(typeof raw.rev === "number" && Number.isInteger(raw.rev) && { rev: raw.rev }),
    }
    if (raw.v !== PROTOCOL_VERSION) return this.event({ ev: "error", code: "bad_version", ...ref })
    if (typeof raw.tok !== "string" || !this.flash.tokens.includes(raw.tok)) return this.event({ ev: "error", code: "bad_token", ...ref })
    if (payload.length > MAX_PROGRAMME_BYTES) return this.event({ ev: "error", code: "too_big", ...ref })
    const parsed = programmeSchema.safeParse(raw)
    if (!parsed.success) return this.event({ ev: "error", code: "invalid", message: parsed.error.issues[0]?.message, ...ref })
    const programme = parsed.data
    const latest = this.flash.pending ?? this.flash.programme
    if (latest?.meetingId === programme.meetingId) {
      if (programme.rev === latest.rev) return this.event({ ev: "meeting_loaded", meetingId: programme.meetingId, rev: programme.rev })
      if (programme.rev < latest.rev) return this.event({ ev: "error", code: "stale_rev", ...ref })
    }
    if (this.busyItem()) this.flash.pending = programme
    else this.apply(programme)
    this.receivedAt = this.deps.now()
    this.save()
    this.changed()
    // Stored in flash: acknowledged, even when it waits for the speech to end.
    this.event({ ev: "meeting_loaded", meetingId: programme.meetingId, rev: programme.rev })
  }

  private apply(programme: Programme) {
    const sameMeeting = this.flash.programme?.meetingId === programme.meetingId
    const ids = new Set(programme.items.map(item => item.id))
    // Logs of the same meeting are kept; results of any meeting stay queued until acknowledged.
    this.flash.programme = programme
    this.flash.pending = undefined
    this.flash.rehearsal = undefined
    // Changes made on Tommy are kept for the same meeting: re-applied until the site's new rev includes them.
    if (sameMeeting) this.flash.ops.forEach(op => this.applyOp(op))
    else this.flash.ops = []
    for (const item of programme.items) ids.add(item.id)
    this.flash.logs = sameMeeting ? Object.fromEntries(Object.entries(this.flash.logs).filter(([id]) => ids.has(id))) : {}
    if (!this.selectedId || !ids.has(this.selectedId)) this.selectedId = programme.items.find(item => !this.flash.logs[item.id]?.length)?.id
  }

  private onCommand(payload: Uint8Array) {
    let message: { v?: unknown; cmd?: unknown; val?: Record<string, unknown>; tok?: unknown }
    try {
      message = JSON.parse(dec.decode(payload))
    } catch {
      return
    }
    if (message.v !== PROTOCOL_VERSION || typeof message.tok !== "string") return
    const token = message.tok
    if (message.cmd === "pair") {
      const ok = !!this.flash.code && message.val?.code === this.flash.code && message.val?.token === token && token.length >= 12
      if (ok) {
        this.deps.router.publish(pairTopic(this.flash.code!), "", true)
        this.flash.tokens = [...this.flash.tokens.filter(t => t !== token), token]
        this.flash.code = undefined
        this.save()
        this.changed()
      }
      return this.event({ ev: ok ? "paired" : "pairFailed", token })
    }
    if (!this.flash.tokens.includes(token)) return
    if (message.cmd === "unpair") {
      this.flash.tokens = this.flash.tokens.filter(t => t !== token)
      if (!this.flash.tokens.length) this.newPairCode()
    } else if (message.cmd === "ping") this.event({ ev: "pong" })
    else if (message.cmd === "result_ack") {
      const { meetingId, itemId, seq } = message.val ?? {}
      this.flash.queue = this.flash.queue.filter(r => !(r.meetingId === meetingId && r.itemId === itemId && r.seq === seq))
    } else if (message.cmd === "agenda_ack") {
      const { meetingId, seq } = message.val ?? {}
      this.flash.outbox = this.flash.outbox.filter(e => !(e.meetingId === meetingId && e.seq === seq))
    } else return
    this.save()
    this.changed()
  }

  private changed() {
    this.version++
    this.listeners.forEach(listener => listener())
  }

  private key() {
    return `tommy.sim.${this.deps.id}`
  }

  private load(): Flash {
    try {
      const text = this.deps.store.getItem(this.key())
      return text ? { ...emptyFlash(), ...(JSON.parse(text) as Flash) } : emptyFlash()
    } catch {
      return emptyFlash()
    }
  }

  private save() {
    this.deps.store.setItem(this.key(), JSON.stringify(this.flash))
  }
}
