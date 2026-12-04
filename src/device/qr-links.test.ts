import { describe, expect, it } from "vitest"
import type { DeviceResult } from "./protocol"
import { compactResults, decodeResults, expandResults, pairLink, parseImportQuery, parsePairQuery, payloadKey, QR_CHUNK_CHARS, resultsLinks } from "./qr-links"

const query = (link: string) => new URLSearchParams(link.split("?")[1])
const T0 = 1_760_000_000_000

const result = (itemId: string, seq: number, start: number, ms: number, extra: DeviceResult["actions"] = []): DeviceResult => ({
  v: 1,
  type: "result",
  meetingId: "pinelands",
  itemId,
  actions: [{ type: "start", at: start }, ...extra, { type: "stop", at: start + ms }],
  elapsedMs: ms + extra.reduce((sum, a) => sum + (a.type === "offset" ? a.ms : 0), 0),
  signalReached: "amber",
  seq,
  clock: "epoch",
})

describe("pairing link", () => {
  it("opens #/pair with the code and the device id, and is read back", () => {
    const link = pairLink("https://tommy.test", "482913", "tommy-01")
    expect(link).toBe("https://tommy.test/#/pair?code=482913&id=tommy-01")
    expect(parsePairQuery(query(link))).toEqual({ code: "482913", id: "tommy-01" })
  })
  it("refuses a bad code or id", () => {
    expect(parsePairQuery(new URLSearchParams("code=12345&id=x"))).toBeUndefined()
    expect(parsePairQuery(new URLSearchParams("code=123456&id=a b"))).toBeUndefined()
  })
})

describe("results by QR code", () => {
  it("decodes the link the firmware builds (golden from pio test, lib/tommy_core/src/qr.cpp)", async () => {
    const link =
      "https://tommy.test/#/import?d=q1YqU7Iy1FHKVLJSKsnPza3UNTBU0lHKBXILMvNScxLzUoqB_CIlq-hohIiuuZKOIRAqJSrpAMWBKgzNzQzgIFYnWqlEScfYHMyJBXERWi2UdIxAWtPRtEJVQ7UamEK0xtYCAA&p=1-1&k=10u9z9q"
    const decoded = await decodeResults([parseImportQuery(query(link))!])
    expect(decoded?.deviceId).toBe("tommy-01")
    expect(decoded?.results.map(r => [r.itemId, r.seq, r.elapsedMs, r.signalReached])).toEqual([
      ["pinelands-7", 1, 370_000, "amber"],
      ["pinelands-8", 2, 305_000, "green"],
    ])
  })

  it("round-trips every action, including offsets and edits with their reason", async () => {
    const results = [
      result("a", 1, T0, 370_000, [{ type: "offset", at: T0 + 1000, ms: 10_000 }]),
      result("b", 2, T0 + 400_000, 120_000, [{ type: "edit", at: T0 + 410_000, ms: 125_000, reason: "Started late" }]),
    ]
    const links = await resultsLinks("https://tommy.test", "tommy-01", "pinelands", results)
    expect(links).toHaveLength(1)
    const decoded = await decodeResults(links.map(link => parseImportQuery(query(link))!))
    expect(decoded?.results.map(r => r.actions)).toEqual(results.map(r => r.actions))
    expect(expandResults(compactResults("tommy-01", "pinelands", results))?.results[0].elapsedMs).toBe(380_000)
  })

  it("splits a big meeting into numbered parts that decode in any order, and only when all are there", async () => {
    const many = Array.from({ length: 40 }, (_, i) => result(`item-${i}-${(i * 7919).toString(36)}`, i + 1, T0 + i * 977_123, 60_000 + i * 3_517))
    const links = await resultsLinks("https://tommy.test", "tommy-01", "pinelands", many)
    expect(links.length).toBeGreaterThan(1)
    const parts = links.map(link => parseImportQuery(query(link))!)
    expect(parts.every(part => part.data.length <= QR_CHUNK_CHARS && part.count === links.length)).toBe(true)
    expect(await decodeResults(parts.slice(1))).toBeUndefined()
    expect((await decodeResults([...parts].reverse()))?.results).toHaveLength(40)
  })

  it("refuses damaged data", async () => {
    const [link] = await resultsLinks("https://tommy.test", "tommy-01", "pinelands", [result("a", 1, T0, 1000)])
    const part = parseImportQuery(query(link))!
    const tampered = { ...part, data: part.data.slice(0, -2) + (part.data.endsWith("AA") ? "BB" : "AA") }
    expect(await decodeResults([tampered])).toBeUndefined()
    expect(await decodeResults([{ ...tampered, key: payloadKey(tampered.data) }])).toBeUndefined()
    expect(parseImportQuery(new URLSearchParams("d=abc&p=3-2"))).toBeUndefined()
    expect(expandResults({ v: 2 })).toBeUndefined()
  })
})
