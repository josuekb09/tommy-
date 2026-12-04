import { z } from "zod"

/**
 * Tommy devices reached through the MQTT broker (EMQX Cloud Serverless or HiveMQ Cloud): pairing only.
 * The broker login and the paired devices are kept in this browser only (localStorage): nothing is
 * built into the website, so the public site never contains a password.
 * Protocol: docs/DEVICE_PROTOCOL.md.
 */

const brokerSchema = z.object({ host: z.string().min(3), username: z.string(), password: z.string() })
export type BrokerConfig = z.infer<typeof brokerSchema>

const deviceSchema = z.object({
  id: z.string().regex(/^[A-Za-z0-9_-]{1,32}$/),
  name: z.string().max(60),
  token: z.string().min(12).max(39),
  place: z.string().max(60).optional(),
  pairedAt: z.number(),
})
export type PairedDevice = z.infer<typeof deviceSchema>

const BROKER_KEY = "tommy.cloud.broker"
const DEVICES_KEY = "tommy.cloud.devices"

function read(key: string): unknown {
  try {
    const text = localStorage.getItem(key)
    return text ? JSON.parse(text) : undefined
  } catch {
    return undefined
  }
}
function write(key: string, value: unknown) {
  try {
    if (value === undefined) localStorage.removeItem(key)
    else localStorage.setItem(key, JSON.stringify(value))
  } catch {
    // private mode or storage full: the page still works for this visit
  }
}

/** "wss://abc.s1.eu.hivemq.cloud:8884/mqtt" or "abc.s1.eu.hivemq.cloud" -> "abc.s1.eu.hivemq.cloud" */
export function cleanHost(input: string): string {
  return input
    .trim()
    .replace(/^[a-z]+:\/\//i, "")
    .replace(/[/:].*$/, "")
    .toLowerCase()
}
export const isValidHost = (host: string) => /^[a-z0-9]([a-z0-9-]*[a-z0-9])?(\.[a-z0-9]([a-z0-9-]*[a-z0-9])?)+$/.test(host)
/**
 * The brokers the site may reach (public/_headers, connect-src), with their secure WebSocket port:
 * EMQX Cloud Serverless on 8084, HiveMQ Cloud on 8884. The device uses MQTT over TLS on 8883 for both.
 */
const brokerPorts: [suffix: string, port: number][] = [
  [".emqxsl.com", 8084],
  [".hivemq.cloud", 8884],
]
export const isSupportedBroker = (host: string) => brokerPorts.some(([suffix]) => host.endsWith(suffix))
export function brokerUrl(config: BrokerConfig): string {
  const port = brokerPorts.find(([suffix]) => config.host.endsWith(suffix))?.[1] ?? 8884
  return `wss://${config.host}:${port}/mqtt`
}

export function loadBroker(): BrokerConfig | undefined {
  const parsed = brokerSchema.safeParse(read(BROKER_KEY))
  return parsed.success ? parsed.data : undefined
}
export function saveBroker(config: BrokerConfig | undefined) {
  write(BROKER_KEY, config)
}

export function loadDevices(): PairedDevice[] {
  const parsed = z.array(deviceSchema).safeParse(read(DEVICES_KEY))
  return parsed.success ? parsed.data : []
}
export function saveDevices(devices: PairedDevice[]) {
  write(DEVICES_KEY, devices)
}
/** Adds or replaces a device (same id), newest first. */
export function upsertDevice(devices: PairedDevice[], device: PairedDevice): PairedDevice[] {
  return [device, ...devices.filter(d => d.id !== device.id)]
}

export function newToken(): string {
  const bytes = new Uint8Array(16)
  crypto.getRandomValues(bytes)
  return Array.from(bytes, b => b.toString(16).padStart(2, "0")).join("")
}

/** "482 913", "482913" or "482-913" -> "482913"; anything else -> null */
export function pairCode(input: string): string | null {
  const digits = input.replace(/[\s-]/g, "")
  return /^\d{6}$/.test(digits) ? digits : null
}

/** The device link topics (docs/DEVICE_PROTOCOL.md). */
export const topicsFor = (id: string) => ({
  /** site → device, retained: the meeting programme */
  meeting: `tommy/${id}/meeting`,
  /** site → device: one-off commands, with the token */
  cmd: `tommy/${id}/cmd`,
  /** device → site: acknowledgements and errors */
  event: `tommy/${id}/event`,
  /** device → site: one finished speech */
  result: `tommy/${id}/result`,
  /** device → site, retained (last will): "online" / "offline" */
  status: `tommy/${id}/status`,
})
export const pairTopic = (code: string) => `tommy/pair/${code}`

/** Every command to a paired device carries its token; the device ignores commands without one. */
export function command(token: string, cmd: string, val?: unknown): string {
  return JSON.stringify(val === undefined ? { v: 1, cmd, tok: token } : { v: 1, cmd, val, tok: token })
}

/** The pairing announcement a device publishes (retained) on tommy/pair/<code>. */
export const announceSchema = z.object({
  id: z.string().regex(/^[A-Za-z0-9_-]{1,32}$/),
  name: z.string().optional(),
  place: z.string().optional(),
  fw: z.string().optional(),
})

/** The pairing answer on tommy/<id>/event: { ev: "paired" | "pairFailed", token }. */
export const eventSchema = z.object({ ev: z.string(), token: z.string().optional(), name: z.string().optional() })

export function parseJson<T>(schema: z.ZodType<T>, bytes: Uint8Array): T | undefined {
  try {
    const parsed = schema.safeParse(JSON.parse(new TextDecoder().decode(bytes)))
    return parsed.success ? parsed.data : undefined
  } catch {
    return undefined
  }
}

/** A friendly name for this browser, shown on the device ("Chrome on Windows"). */
export function browserName(userAgent: string): string {
  const browser = /Edg\//.test(userAgent)
    ? "Edge"
    : /OPR\//.test(userAgent)
      ? "Opera"
      : /Firefox\//.test(userAgent)
        ? "Firefox"
        : /Chrome\//.test(userAgent)
          ? "Chrome"
          : /Safari\//.test(userAgent)
            ? "Safari"
            : "Browser"
  const os = /Android/.test(userAgent)
    ? "Android"
    : /iPhone|iPad/.test(userAgent)
      ? "iPhone"
      : /Windows/.test(userAgent)
        ? "Windows"
        : /Mac OS X/.test(userAgent)
          ? "Mac"
          : /Linux/.test(userAgent)
            ? "Linux"
            : "a computer"
  return `${browser} on ${os}`
}
