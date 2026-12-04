import { topicMatches, type MqttStatus } from "../cloud/mqtt"

/**
 * What the device link needs from a broker connection. MqttClient (src/cloud/mqtt.ts)
 * fits it as is; the local bus below fits it too, so the simulator and the tests
 * run the exact same protocol without a broker.
 */
export interface Transport {
  readonly status: MqttStatus
  readonly error: string
  onStatus: (status: MqttStatus, error: string) => void
  onMessage: (topic: string, payload: Uint8Array, retain: boolean) => void
  connect(): void
  close(): void
  subscribe(topic: string): void
  publish(topic: string, payload: string | Uint8Array, retain?: boolean): boolean
}

export type Handler = (topic: string, payload: Uint8Array, retain: boolean) => void

/**
 * Several listeners over one transport. Subscribing twice to the same filter is
 * harmless; every message goes to each handler whose filter matches.
 */
export function createRouter(transport: Transport) {
  const handlers = new Set<{ filter: string; handler: Handler }>()
  const statusListeners = new Set<(status: MqttStatus, error: string) => void>()
  transport.onMessage = (topic, payload, retain) => {
    for (const entry of [...handlers]) if (topicMatches(entry.filter, topic)) entry.handler(topic, payload, retain)
  }
  transport.onStatus = (status, error) => statusListeners.forEach(listener => listener(status, error))
  return {
    transport,
    get status() {
      return transport.status
    },
    listen(filter: string, handler: Handler): () => void {
      const entry = { filter, handler }
      handlers.add(entry)
      transport.subscribe(filter)
      return () => void handlers.delete(entry)
    },
    onStatus(listener: (status: MqttStatus, error: string) => void): () => void {
      statusListeners.add(listener)
      return () => void statusListeners.delete(listener)
    },
    publish: (topic: string, payload: string, retain = false) => transport.publish(topic, payload, retain),
  }
}
export type Router = ReturnType<typeof createRouter>

/** The part of BroadcastChannel the local bus uses. */
export type ChannelLike = { postMessage(data: unknown): void; onmessage: ((event: { data: unknown }) => void) | null; close(): void }
/** The part of localStorage the local bus uses for retained messages. */
export type KeyValue = { getItem(key: string): string | null; setItem(key: string, value: string): void }

type BusFrame = { topic: string; payload: string; retain: boolean }
const RETAINED_KEY = "tommy.bus.retained"
const enc = new TextEncoder()
const dec = new TextDecoder()

/**
 * A broker stand-in for one browser: messages travel between tabs over a
 * BroadcastChannel, and retained messages live in localStorage, as a broker
 * would keep them. Same rules as MQTT: a retained message is delivered on
 * subscribe, and an empty retained payload deletes it.
 */
export class LocalBus implements Transport {
  status: MqttStatus = "idle"
  error = ""
  onStatus: (status: MqttStatus, error: string) => void = () => {}
  onMessage: (topic: string, payload: Uint8Array, retain: boolean) => void = () => {}
  private channel?: ChannelLike
  private filters = new Set<string>()

  constructor(
    private openChannel: () => ChannelLike,
    private store: KeyValue,
  ) {}

  connect() {
    this.channel = this.openChannel()
    this.channel.onmessage = event => {
      const frame = event.data as BusFrame
      if (frame && typeof frame.topic === "string") this.deliver(frame.topic, frame.payload, false)
    }
    // Like a broker's CONNACK: asynchronous, then every filter is subscribed again.
    queueMicrotask(() => {
      if (!this.channel) return
      this.status = "connected"
      this.onStatus("connected", "")
      for (const filter of this.filters) this.sendRetained(filter)
    })
  }

  close() {
    this.channel?.close()
    this.channel = undefined
    this.status = "idle"
    this.onStatus("idle", "")
  }

  subscribe(filter: string) {
    const isNew = !this.filters.has(filter)
    this.filters.add(filter)
    if (isNew && this.status === "connected") this.sendRetained(filter)
  }

  publish(topic: string, payload: string | Uint8Array, retain = false): boolean {
    if (this.status !== "connected" || !this.channel) return false
    const text = typeof payload === "string" ? payload : dec.decode(payload)
    if (retain) {
      const retained = this.retained()
      if (text === "") delete retained[topic]
      else retained[topic] = text
      this.store.setItem(RETAINED_KEY, JSON.stringify(retained))
    }
    // As with MQTT, current subscribers still receive an empty payload: readers ignore empty payloads.
    this.channel.postMessage({ topic, payload: text, retain } satisfies BusFrame)
    this.deliver(topic, text, false)
    return true
  }

  private deliver(topic: string, payload: string, retain: boolean) {
    if ([...this.filters].some(filter => topicMatches(filter, topic))) this.onMessage(topic, enc.encode(payload), retain)
  }

  private sendRetained(filter: string) {
    for (const [topic, payload] of Object.entries(this.retained())) if (topicMatches(filter, topic)) this.onMessage(topic, enc.encode(payload), true)
  }

  private retained(): Record<string, string> {
    try {
      const parsed: unknown = JSON.parse(this.store.getItem(RETAINED_KEY) ?? "{}")
      return parsed && typeof parsed === "object" ? (parsed as Record<string, string>) : {}
    } catch {
      return {}
    }
  }
}

/** A bus for this browser: BroadcastChannel between tabs, retained messages in localStorage. */
export const browserBus = () => new LocalBus(() => new BroadcastChannel("tommy-device-bus") as unknown as ChannelLike, localStorage)

/**
 * In-memory hub for tests: channels deliver to every other channel
 * asynchronously, like BroadcastChannel, and share one retained store.
 */
export function createMemoryHub() {
  const channels = new Set<ChannelLike>()
  const data = new Map<string, string>()
  const store: KeyValue = { getItem: key => data.get(key) ?? null, setItem: (key, value) => void data.set(key, value) }
  const open = (): ChannelLike => {
    const channel: ChannelLike = {
      onmessage: null,
      postMessage(message) {
        const copy = structuredClone(message)
        for (const other of channels) if (other !== channel) queueMicrotask(() => other.onmessage?.({ data: copy }))
      },
      close: () => void channels.delete(channel),
    }
    channels.add(channel)
    return channel
  }
  return { bus: () => new LocalBus(open, store), store }
}
