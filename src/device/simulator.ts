import type { Signal, TimingAction, TimingProfile } from "../domain"
import { applyAction, elapsedAt, replay, signalAt, stateOf, type Clock } from "../engine/timing"
import { topicsFor, pairTopic } from "../cloud/devices"
import {
  MAX_PROGRAMME_BYTES,
  PROTOCOL_VERSION,
  fromShortProfile,
  programmeSchema,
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
}

export type SimInput = "start" | "stop" | "offset" | "undo"
export type SimItemView = ProgrammeItem & { status: "idle" | "running" | "paused" | "stopped"; elapsedMs: number; signal: Signal }

const OFFSET_MS = 10_000
const dec = new TextDecoder()
const emptyFlash = (): Flash => ({ tokens: [], logs: {}, seq: 0, queue: [] })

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

  items(): SimItemView[] {
    const now = this.deps.now()
    return (this.flash.programme?.items ?? []).map(item => {
      const log = this.flash.logs[item.id] ?? []
      const state = stateOf(log)
      const elapsedMs = elapsedAt(state, state.status === "running" ? now : (log.at(-1)?.at ?? now))
      return {
        ...item,
        status: state.status === "idle" ? "idle" : state.status,
        elapsedMs,
        signal: state.status === "idle" ? "none" : signalAt(elapsedMs, fromShortProfile(item.p)),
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
    const item = this.flash.programme?.items.find(i => i.id === this.selectedId)
    if (!item) return false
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
    // Every change that leaves the speech stopped (Stop, or +10 s after Stop) sends a new result.
    if (stateOf(next).status === "stopped") this.finish(item, next)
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
    this.save()
    this.changed()
    // Stored in flash: acknowledged, even when it waits for the speech to end.
    this.event({ ev: "meeting_loaded", meetingId: programme.meetingId, rev: programme.rev })
  }

  private apply(programme: Programme) {
    const sameMeeting = this.flash.programme?.meetingId === programme.meetingId
    const ids = new Set(programme.items.map(item => item.id))
    // Logs of the same meeting are kept; results of any meeting stay queued until acknowledged.
    this.flash.logs = sameMeeting ? Object.fromEntries(Object.entries(this.flash.logs).filter(([id]) => ids.has(id))) : {}
    this.flash.programme = programme
    this.flash.pending = undefined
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
