import type { Signal, TimingAction } from "../domain"
import { elapsedAt, stateOf } from "../engine/timing"
import { PROTOCOL_VERSION, type DeviceResult } from "./protocol"

/**
 * Links that Tommy shows as QR codes (docs/DEVICE_PROTOCOL.md, "QR codes"):
 * pairing, and the meeting's results for a phone with no broker connection.
 * The firmware builds the same strings (lib/tommy_core/src/qr.cpp).
 */

/** The data part of one results QR code stays under this many characters, so the code stays readable on Tommy's screen. */
export const QR_CHUNK_CHARS = 200

export const pairLink = (site: string, code: string, id: string) => `${site}/#/pair?code=${code}&id=${encodeURIComponent(id)}`

export function parsePairQuery(query: URLSearchParams): { code: string; id: string } | undefined {
  const code = query.get("code") ?? ""
  const id = query.get("id") ?? ""
  return /^\d{6}$/.test(code) && /^[A-Za-z0-9_-]{1,32}$/.test(id) ? { code, id } : undefined
}

const actionCodes = { start: "s", pause: "p", resume: "r", stop: "t", reset: "z", offset: "o", edit: "e", undo: "u" } as const
const signalCodes = { none: "n", green: "g", amber: "a", red: "r", overtime: "o", disqualified: "d" } as const
const invert = <K extends string, V extends string>(map: Record<K, V>) => Object.fromEntries(Object.entries(map).map(([k, v]) => [v, k])) as Record<V, K>
const actionOf: Record<string, TimingAction["type"] | undefined> = invert(actionCodes)
const signalOf: Record<string, Signal | undefined> = invert(signalCodes)

/** [code, at (first absolute, then the gap since the previous action), ms?, reason?] */
type CompactAction = [string, number, number?, string?]
/** [itemId, seq, clock (1 epoch, 0 device), signal code, actions] */
type CompactResult = [string, number, 0 | 1, string, CompactAction[]]
export type CompactResults = { v: 1; i: string; m: string; r: CompactResult[] }

/** The results of one meeting in a few bytes: action types and signals as letters, times as gaps. */
export function compactResults(deviceId: string, meetingId: string, results: DeviceResult[]): CompactResults {
  return {
    v: PROTOCOL_VERSION,
    i: deviceId,
    m: meetingId,
    r: results.map(result => [
      result.itemId,
      result.seq,
      result.clock === "device" ? 0 : 1,
      signalCodes[result.signalReached],
      result.actions.map((action, index): CompactAction => {
        const at = index === 0 ? action.at : action.at - result.actions[index - 1].at
        if (action.type === "edit") return [actionCodes.edit, at, action.ms, action.reason]
        if (action.type === "offset") return [actionCodes.offset, at, action.ms]
        return [actionCodes[action.type], at]
      }),
    ]),
  }
}

/** Back to device results, or undefined when the data is not a valid v1 payload. */
export function expandResults(data: unknown): { deviceId: string; meetingId: string; results: DeviceResult[] } | undefined {
  const c = data as CompactResults
  if (!c || c.v !== PROTOCOL_VERSION || typeof c.i !== "string" || typeof c.m !== "string" || !Array.isArray(c.r)) return undefined
  const results: DeviceResult[] = []
  for (const entry of c.r) {
    if (!Array.isArray(entry) || entry.length !== 5) return undefined
    const [itemId, seq, clock, signal, compact] = entry
    if (typeof itemId !== "string" || !Number.isInteger(seq) || !Array.isArray(compact) || !compact.length || !signalOf[signal]) return undefined
    let at = 0
    const actions: TimingAction[] = []
    for (const [index, [code, gap, ms, reason]] of compact.entries()) {
      const type = actionOf[code]
      if (!type || !Number.isInteger(gap)) return undefined
      at = index === 0 ? gap : at + gap
      if (type === "edit") actions.push({ type, at, ms: ms ?? 0, reason: reason ?? "" })
      else if (type === "offset") actions.push({ type, at, ms: ms ?? 0 })
      else actions.push({ type, at })
    }
    results.push({
      v: PROTOCOL_VERSION,
      type: "result",
      meetingId: c.m,
      itemId,
      actions,
      elapsedMs: elapsedAt(stateOf(actions), at),
      signalReached: signalOf[signal]!,
      seq,
      clock: clock === 0 ? "device" : "epoch",
    })
  }
  return { deviceId: c.i, meetingId: c.m, results }
}

const toBase64Url = (bytes: Uint8Array) =>
  btoa(String.fromCharCode(...bytes))
    .replace(/\+/g, "-")
    .replace(/\//g, "_")
    .replace(/=+$/, "")
const fromBase64Url = (text: string) => Uint8Array.from(atob(text.replace(/-/g, "+").replace(/_/g, "/")), char => char.charCodeAt(0))

async function pipe(bytes: Uint8Array, stream: CompressionStream | DecompressionStream): Promise<Uint8Array> {
  const out = new Blob([bytes as BlobPart]).stream().pipeThrough(stream)
  return new Uint8Array(await new Response(out).arrayBuffer())
}

/** FNV-1a (32 bits) in base 36: groups the parts of one payload and checks them once joined. */
export function payloadKey(text: string): string {
  let hash = 0x811c9dc5
  for (let i = 0; i < text.length; i++) hash = Math.imul(hash ^ text.charCodeAt(i), 0x01000193) >>> 0
  return hash.toString(36)
}

/** compact JSON → deflate-raw → base64url, split into numbered QR links. */
export async function resultsLinks(site: string, deviceId: string, meetingId: string, results: DeviceResult[]): Promise<string[]> {
  const json = JSON.stringify(compactResults(deviceId, meetingId, results))
  const data = toBase64Url(await pipe(new TextEncoder().encode(json), new CompressionStream("deflate-raw")))
  const parts: string[] = []
  for (let i = 0; i < data.length; i += QR_CHUNK_CHARS) parts.push(data.slice(i, i + QR_CHUNK_CHARS))
  const key = payloadKey(data)
  return parts.map((part, index) => `${site}/#/import?d=${part}&p=${index + 1}-${parts.length}&k=${key}`)
}

export type ImportPart = { data: string; index: number; count: number; key: string }

export function parseImportQuery(query: URLSearchParams): ImportPart | undefined {
  const data = query.get("d") ?? ""
  const match = /^(\d{1,2})-(\d{1,2})$/.exec(query.get("p") ?? "1-1")
  const key = query.get("k") ?? payloadKey(data)
  if (!/^[A-Za-z0-9_-]+$/.test(data) || !match) return undefined
  const index = Number(match[1])
  const count = Number(match[2])
  return index >= 1 && index <= count ? { data, index, count, key } : undefined
}

/** Joins every part (in order), checks the key, inflates and expands. Undefined when a part is missing or the data is damaged. */
export async function decodeResults(parts: ImportPart[]) {
  const count = parts[0]?.count ?? 0
  const ordered = Array.from({ length: count }, (_, i) => parts.find(part => part.index === i + 1))
  if (!count || ordered.some(part => !part)) return undefined
  const data = ordered.map(part => part!.data).join("")
  if (payloadKey(data) !== parts[0].key) return undefined
  try {
    const json = new TextDecoder().decode(await pipe(fromBase64Url(data), new DecompressionStream("deflate-raw")))
    return expandResults(JSON.parse(json))
  } catch {
    return undefined
  }
}
