import { deviceEventSchema } from "./protocol"
import { errorText } from "./link"

/**
 * Plan B without internet (DEVICE_PROTOCOL.md, "By cable"): the same programme
 * JSON, one line, over Tommy's USB serial port (Web Serial, Chrome and Edge).
 * Tommy checks it exactly as over the broker and answers with the same event, one line.
 */

/** The part of the Web Serial SerialPort this needs, so tests can pass a fake. */
export type SerialPortLike = {
  open(options: { baudRate: number }): Promise<void>
  close(): Promise<void>
  readable: ReadableStream<Uint8Array> | null
  writable: WritableStream<Uint8Array> | null
}

export const CABLE_BAUD = 115_200
export const CABLE_TIMEOUT_MS = 10_000

export const cableSupported = (nav: Navigator | undefined = typeof navigator === "undefined" ? undefined : navigator) => !!nav && "serial" in nav

export type CableOutcome = { ok: true; meetingId: string; rev: number } | { ok: false; reason: string; meetingId?: string; rev?: number }

export async function sendByCable(
  port: SerialPortLike,
  json: string,
  ref: { meetingId: string; rev: number },
  timeoutMs = CABLE_TIMEOUT_MS,
): Promise<CableOutcome> {
  try {
    await port.open({ baudRate: CABLE_BAUD })
  } catch {
    return { ok: false, ...ref, reason: "The cable connection could not be opened. Close other programs that use Tommy's port, then try again." }
  }
  const reader = port.readable?.getReader()
  try {
    const writer = port.writable?.getWriter()
    if (!writer || !reader) return { ok: false, ...ref, reason: "Tommy's port cannot be used." }
    await writer.write(new TextEncoder().encode(`${json}\n`))
    writer.releaseLock()
    let timer: ReturnType<typeof setTimeout> | undefined
    const timeout = new Promise<CableOutcome>(resolve => {
      timer = setTimeout(() => resolve({ ok: false, ...ref, reason: "Tommy did not answer over the cable. Check that it is on, then send again." }), timeoutMs)
    })
    const answer = (async (): Promise<CableOutcome> => {
      const decoder = new TextDecoder()
      let buffer = ""
      for (;;) {
        const { value, done } = await reader.read()
        if (done) return { ok: false, ...ref, reason: "The cable was disconnected." }
        buffer += decoder.decode(value, { stream: true })
        let newline: number
        while ((newline = buffer.indexOf("\n")) >= 0) {
          const line = buffer.slice(0, newline).trim()
          buffer = buffer.slice(newline + 1)
          const event = parseEvent(line)
          if (event?.ev === "meeting_loaded" && event.meetingId === ref.meetingId && event.rev === ref.rev) return { ok: true, ...ref }
          if (event?.ev === "error" && (event.rev === undefined || event.rev === ref.rev))
            return { ok: false, ...ref, reason: errorText[event.code] ?? `Tommy refused the programme (${event.code}).` }
          // Anything else (boot messages, logs) is not for us.
        }
      }
    })()
    const outcome = await Promise.race([answer, timeout])
    clearTimeout(timer)
    return outcome
  } finally {
    await reader?.cancel().catch(() => {})
    reader?.releaseLock()
    await port.close().catch(() => {})
  }
}

function parseEvent(line: string) {
  try {
    const parsed = deviceEventSchema.safeParse(JSON.parse(line))
    return parsed.success ? parsed.data : undefined
  } catch {
    return undefined
  }
}
