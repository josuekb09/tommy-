import { describe, expect, it } from "vitest"
import { cableSupported, sendByCable, type SerialPortLike } from "./cable"

/** A USB serial port whose other end answers each line with `reply(line)`. */
function fakePort(reply: (line: string) => string[] | undefined) {
  const written: string[] = []
  let push: ((text: string) => void) | undefined
  let opened = false
  const enc = new TextEncoder()
  const port: SerialPortLike & { written: string[]; opened: () => boolean } = {
    written,
    opened: () => opened,
    open: async () => void (opened = true),
    close: async () => void (opened = false),
    readable: new ReadableStream<Uint8Array>({ start: controller => void (push = text => controller.enqueue(enc.encode(text))) }),
    writable: new WritableStream<Uint8Array>({
      write: chunk => {
        const line = new TextDecoder().decode(chunk)
        written.push(line)
        // Boot noise first, then the answer split across two chunks.
        const answer = reply(line.trim())
        if (answer) {
          const text = `[boot] tommy fw 0.1\n${answer.join("\n")}\n`
          setTimeout(() => push!(text.slice(0, 10)), 1)
          setTimeout(() => push!(text.slice(10)), 2)
        }
      },
    }),
  }
  return port
}

const ref = { meetingId: "pinelands", rev: 3 }

describe("sending the programme by cable", () => {
  it("writes the JSON as one line and succeeds on meeting_loaded for this rev", async () => {
    const port = fakePort(() => [JSON.stringify({ ev: "meeting_loaded", meetingId: "pinelands", rev: 3 })])
    expect(await sendByCable(port, '{"v":1}', ref, 500)).toEqual({ ok: true, ...ref })
    expect(port.written).toEqual(['{"v":1}\n'])
    expect(port.opened()).toBe(false)
  })

  it("says why Tommy refused it", async () => {
    const port = fakePort(() => [JSON.stringify({ ev: "error", code: "bad_token", meetingId: "pinelands", rev: 3 })])
    const outcome = await sendByCable(port, "{}", ref, 500)
    expect(outcome.ok).toBe(false)
    expect(!outcome.ok && outcome.reason).toMatch(/pair/i)
  })

  it("gives up when Tommy does not answer", async () => {
    const outcome = await sendByCable(
      fakePort(() => undefined),
      "{}",
      ref,
      30,
    )
    expect(outcome).toMatchObject({ ok: false, reason: expect.stringMatching(/did not answer/) })
  })

  it("is offered only where Web Serial exists", () => {
    expect(cableSupported({ serial: {} } as unknown as Navigator)).toBe(true)
    expect(cableSupported({} as Navigator)).toBe(false)
  })
})
