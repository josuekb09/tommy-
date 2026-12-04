/**
 * A small MQTT 3.1.1 client over WebSocket (subprotocol "mqtt"), enough for the Tommy device page:
 * CONNECT with username/password, SUBSCRIBE (QoS 0), PUBLISH (QoS 0, optional retain), PINGREQ, DISCONNECT.
 * No dependency: the packet code is pure and unit-tested in mqtt.test.ts.
 */

type Bytes = Uint8Array<ArrayBuffer>
const enc = new TextEncoder()
const dec = new TextDecoder()

export function encodeLength(length: number): number[] {
  if (length < 0 || length > 268_435_455) throw new RangeError("MQTT packet too large")
  const out: number[] = []
  do {
    let byte = length % 128
    length = Math.floor(length / 128)
    if (length > 0) byte |= 0x80
    out.push(byte)
  } while (length > 0)
  return out
}

function str(text: string): number[] {
  const bytes = enc.encode(text)
  return [bytes.length >> 8, bytes.length & 0xff, ...bytes]
}

function packet(header: number, body: number[] | Uint8Array): Bytes {
  const len = encodeLength(body.length)
  const out = new Uint8Array(1 + len.length + body.length)
  out[0] = header
  out.set(len, 1)
  out.set(body, 1 + len.length)
  return out
}

export function connectPacket(clientId: string, username: string, password: string, keepAliveSec: number): Bytes {
  const flags = 0x02 | (username ? 0x80 : 0) | (password ? 0x40 : 0) // clean session
  const body = [...str("MQTT"), 4, flags, keepAliveSec >> 8, keepAliveSec & 0xff, ...str(clientId)]
  if (username) body.push(...str(username))
  if (password) body.push(...str(password))
  return packet(0x10, body)
}

export function subscribePacket(packetId: number, topics: string[]): Bytes {
  const body = [packetId >> 8, packetId & 0xff]
  for (const topic of topics) body.push(...str(topic), 0)
  return packet(0x82, body)
}

export function publishPacket(topic: string, payload: string | Uint8Array, retain = false): Bytes {
  const data = typeof payload === "string" ? enc.encode(payload) : payload
  const head = str(topic)
  const body = new Uint8Array(head.length + data.length)
  body.set(head)
  body.set(data, head.length)
  return packet(0x30 | (retain ? 1 : 0), body)
}

export const pingPacket = (): Bytes => new Uint8Array([0xc0, 0])
export const disconnectPacket = (): Bytes => new Uint8Array([0xe0, 0])

export type Packet =
  | { type: "connack"; code: number }
  | { type: "suback" }
  | { type: "pingresp" }
  | { type: "publish"; topic: string; payload: Uint8Array; retain: boolean }
  | { type: "other"; header: number }

/** Splits a byte stream into whole packets; returns the packets and the unfinished tail. */
export function readPackets(buffer: Uint8Array): { packets: Packet[]; rest: Uint8Array } {
  const packets: Packet[] = []
  let at = 0
  while (at < buffer.length) {
    let length = 0
    let multiplier = 1
    let i = at + 1
    let done = false
    while (i < buffer.length && i < at + 5) {
      const byte = buffer[i++]
      length += (byte & 0x7f) * multiplier
      multiplier *= 128
      if (!(byte & 0x80)) {
        done = true
        break
      }
    }
    if (!done || i + length > buffer.length) break
    const header = buffer[at]
    const body = buffer.subarray(i, i + length)
    const kind = header >> 4
    if (kind === 2) packets.push({ type: "connack", code: body[1] ?? 255 })
    else if (kind === 9) packets.push({ type: "suback" })
    else if (kind === 13) packets.push({ type: "pingresp" })
    else if (kind === 3) {
      const topicLength = (body[0] << 8) | body[1]
      const topic = dec.decode(body.subarray(2, 2 + topicLength))
      const qos = (header >> 1) & 3
      const start = 2 + topicLength + (qos > 0 ? 2 : 0)
      packets.push({ type: "publish", topic, payload: body.slice(start), retain: (header & 1) === 1 })
    } else packets.push({ type: "other", header })
    at = i + length
  }
  return { packets, rest: buffer.slice(at) }
}

/** Topic filter match with + and # wildcards. */
export function topicMatches(filter: string, topic: string): boolean {
  const f = filter.split("/")
  const t = topic.split("/")
  for (let i = 0; i < f.length; i++) {
    if (f[i] === "#") return true
    if (i >= t.length) return false
    if (f[i] !== "+" && f[i] !== t[i]) return false
  }
  return f.length === t.length
}

export type MqttStatus = "idle" | "connecting" | "connected" | "error"
export const CONNACK_ERRORS: Record<number, string> = {
  1: "The broker does not accept this MQTT version.",
  2: "The broker refused this client ID.",
  3: "The broker is not available right now.",
  4: "Wrong broker username or password.",
  5: "This username is not allowed to connect.",
}

export interface MqttOptions {
  url: string
  username: string
  password: string
  clientId?: string
  keepAliveSec?: number
}

/** One connection to the broker; reconnects by itself and re-subscribes. */
export class MqttClient {
  private socket?: WebSocket
  private buffer: Uint8Array = new Uint8Array(0)
  private topics = new Set<string>()
  private packetId = 1
  private ping?: ReturnType<typeof setInterval>
  private retry?: ReturnType<typeof setTimeout>
  private retryMs = 2_000
  private closed = false
  status: MqttStatus = "idle"
  error = ""
  onStatus: (status: MqttStatus, error: string) => void = () => {}
  onMessage: (topic: string, payload: Uint8Array, retain: boolean) => void = () => {}

  constructor(private options: MqttOptions) {}

  connect() {
    this.closed = false
    this.setStatus("connecting", "")
    let socket: WebSocket
    try {
      socket = new WebSocket(this.options.url, "mqtt")
    } catch {
      this.setStatus("error", "That broker address is not valid.")
      return
    }
    socket.binaryType = "arraybuffer"
    this.socket = socket
    socket.onopen = () => {
      const id = this.options.clientId ?? `tommy-web-${Math.random().toString(16).slice(2, 10)}`
      socket.send(connectPacket(id, this.options.username, this.options.password, this.options.keepAliveSec ?? 30))
    }
    socket.onmessage = event => this.receive(new Uint8Array(event.data as ArrayBuffer))
    socket.onerror = () => {
      if (this.status !== "error") this.setStatus("error", "Cannot reach the broker. Check the address and your internet.")
    }
    socket.onclose = () => {
      clearInterval(this.ping)
      if (this.closed) return
      if (this.status === "connected") this.setStatus("connecting", "")
      this.retry = setTimeout(() => this.connect(), this.retryMs)
      this.retryMs = Math.min(this.retryMs * 2, 30_000)
    }
  }

  close() {
    this.closed = true
    clearInterval(this.ping)
    clearTimeout(this.retry)
    if (this.socket?.readyState === WebSocket.OPEN) this.socket.send(disconnectPacket())
    this.socket?.close()
    this.setStatus("idle", "")
  }

  subscribe(topic: string) {
    this.topics.add(topic)
    if (this.status === "connected") this.socket?.send(subscribePacket(this.nextId(), [topic]))
  }

  unsubscribeLocal(topic: string) {
    this.topics.delete(topic)
  }

  publish(topic: string, payload: string | Uint8Array, retain = false): boolean {
    if (this.status !== "connected" || this.socket?.readyState !== WebSocket.OPEN) return false
    this.socket.send(publishPacket(topic, payload, retain))
    return true
  }

  private nextId() {
    this.packetId = this.packetId >= 65_535 ? 1 : this.packetId + 1
    return this.packetId
  }

  private setStatus(status: MqttStatus, error: string) {
    this.status = status
    this.error = error
    this.onStatus(status, error)
  }

  private receive(chunk: Uint8Array) {
    const joined = new Uint8Array(this.buffer.length + chunk.length)
    joined.set(this.buffer)
    joined.set(chunk, this.buffer.length)
    const { packets, rest } = readPackets(joined)
    this.buffer = rest
    for (const p of packets) {
      if (p.type === "connack") {
        if (p.code !== 0) {
          this.closed = true // wrong password: do not hammer the broker
          this.setStatus("error", CONNACK_ERRORS[p.code] ?? `The broker refused the connection (code ${p.code}).`)
          this.socket?.close()
          return
        }
        this.retryMs = 2_000
        this.setStatus("connected", "")
        if (this.topics.size) this.socket?.send(subscribePacket(this.nextId(), [...this.topics]))
        clearInterval(this.ping)
        this.ping = setInterval(() => this.socket?.readyState === WebSocket.OPEN && this.socket.send(pingPacket()), 25_000)
      } else if (p.type === "publish") this.onMessage(p.topic, p.payload, p.retain)
    }
  }
}
