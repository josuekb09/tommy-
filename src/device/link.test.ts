import { describe, expect, it } from "vitest"
import type { Meeting } from "../domain"
import { command, topicsFor, type PairedDevice } from "../cloud/devices"
import { buildDraft, draftToSegments } from "../engine/import/build"
import { pinelandsSample } from "../engine/import/samples"
import { defaultRules } from "../engine/profiles"
import { DeviceLink, lightText, sendStateText } from "./link"
import { pairWithDevice } from "./pairing"
import { decodeResults, parseImportQuery, parsePairQuery } from "./qr-links"
import type { AgendaEvent, DeviceResult, ImportOutcome } from "./protocol"
import { FakeDevice } from "./simulator"
import { createMemoryHub, createRouter, type KeyValue } from "./transport"

const wait = (ms = 0) => new Promise(resolve => setTimeout(resolve, ms))
const flush = async () => {
  for (let i = 0; i < 5; i++) await wait()
}
const memory = (): KeyValue & { data: Map<string, string> } => {
  const data = new Map<string, string>()
  return { data, getItem: key => data.get(key) ?? null, setItem: (key, value) => void data.set(key, value) }
}
const retained = (hub: ReturnType<typeof createMemoryHub>) => JSON.parse(hub.store.getItem("tommy.bus.retained") ?? "{}") as Record<string, string>

function pinelands(): Meeting {
  let n = 0
  const segments = draftToSegments(buildDraft(pinelandsSample, { rules: defaultRules }), () => `p-${n++}`)
  return { id: "pinelands", date: "2026-10-15", segments, status: "draft", createdAt: 0, updatedAt: 0 }
}

/** A site and a simulated Tommy on one in-memory broker. */
async function world(options: { deviceOnline?: boolean } = {}) {
  const hub = createMemoryHub()
  let now = 1_760_000_000_000
  const clock = () => now
  const deviceRouter = createRouter(hub.bus())
  const device = new FakeDevice({ router: deviceRouter, id: "tommy-01", now: clock, store: memory(), random: () => 0.482913 })
  const siteRouter = createRouter(hub.bus())
  siteRouter.transport.connect()
  const startDevice = async () => {
    deviceRouter.transport.connect()
    device.start()
    await flush()
  }
  if (options.deviceOnline !== false) await startDevice()
  await flush()

  const imported: DeviceResult[] = []
  let outcome: ImportOutcome = { kind: "saved", record: undefined as never, agrees: true }
  const siteStore = memory()
  const agenda: AgendaEvent[] = []
  const makeLink = (paired: PairedDevice) =>
    new DeviceLink({
      router: siteRouter,
      device: paired,
      store: siteStore,
      now: clock,
      ackTimeoutMs: 50,
      importResult: async result => {
        imported.push(result)
        return outcome
      },
      applyAgenda: async event => {
        agenda.push(event)
        return event.itemId !== "unknown"
      },
    })
  return {
    hub,
    device,
    deviceRouter,
    siteRouter,
    startDevice,
    imported,
    agenda,
    makeLink,
    setOutcome: (next: ImportOutcome) => (outcome = next),
    advance: (ms: number) => (now += ms),
  }
}

const token = "f".repeat(32)
const paired: PairedDevice = { id: "tommy-01", name: "Tommy", token, pairedAt: 0 }

async function pairedWorld(options: { deviceOnline?: boolean } = {}) {
  const w = await world(options)
  // Pairing itself is tested below; here the device already knows this browser's token.
  ;(w.device as unknown as { flash: { tokens: string[] } }).flash.tokens.push(token)
  const link = w.makeLink(paired)
  link.start()
  await flush()
  return { ...w, link }
}

describe("pairing", () => {
  it("pairs with the code shown on the device, and the device clears its announcement", async () => {
    const w = await world()
    expect(w.device.code).toBe("482913")
    const outcome = await pairWithDevice(w.siteRouter, "482 913", { browserName: "Chrome on Windows", now: () => 7, settleMs: 0 })
    expect(outcome).toMatchObject({ ok: true, device: { id: "tommy-01", name: "Tommy tommy-01", pairedAt: 7 } })
    expect(outcome.ok && w.device.tokens).toEqual([outcome.ok && outcome.device.token])
    expect(retained(w.hub)["tommy/pair/482913"]).toBeUndefined()
  })

  it("says why pairing failed: bad code, nobody showing it, or a refused code", async () => {
    const w = await world()
    expect(await pairWithDevice(w.siteRouter, "12345", { browserName: "x", now: () => 0 })).toEqual({
      ok: false,
      reason: "The code has 6 digits. You find it on Tommy's screen.",
    })
    expect(await pairWithDevice(w.siteRouter, "111111", { browserName: "x", now: () => 0, announceMs: 30 })).toEqual({
      ok: false,
      reason: "No Tommy is showing this code. Check the code on Tommy's screen.",
    })
  })
})

describe("sending the programme", () => {
  it("loads on Tommy, says so, and then clears the retained copy from the broker", async () => {
    const w = await pairedWorld()
    expect(w.link.sendMeeting({ meeting: pinelands(), rules: defaultRules, title: "Pinelands" })).toMatchObject({ kind: "sending", rev: 1 })
    expect(sendStateText(w.link.sendState)).toBe("Sending…")
    await flush()
    expect(w.link.sendState).toEqual({ kind: "loaded", meetingId: "pinelands", rev: 1 })
    expect(sendStateText(w.link.sendState)).toBe("Loaded on Tommy ✓ (rev 1)")
    expect(w.device.programme?.items.filter(i => i.role === "Speaker")).toHaveLength(3)
    // Names and token stay on the broker only until the device has the programme.
    expect(retained(w.hub)["tommy/tommy-01/meeting"]).toBeUndefined()
    // Each send gets the next rev.
    w.link.sendMeeting({ meeting: pinelands(), rules: defaultRules })
    await flush()
    expect(w.link.sendState).toMatchObject({ kind: "loaded", rev: 2 })
    expect(w.device.programme?.rev).toBe(2)
  })

  it("offline: waits on the broker, then loads when Tommy connects, and only then clears it", async () => {
    const w = await pairedWorld({ deviceOnline: false })
    w.siteRouter.publish(topicsFor("tommy-01").status, "offline", true) // the device's last will
    await flush()
    w.link.sendMeeting({ meeting: pinelands(), rules: defaultRules })
    await wait(80)
    expect(sendStateText(w.link.sendState)).toBe("Tommy is offline: the programme is waiting and will load as soon as it connects")
    expect(retained(w.hub)["tommy/tommy-01/meeting"]).toContain('"rev":1')

    await w.startDevice()
    await flush()
    expect(w.link.sendState).toEqual({ kind: "loaded", meetingId: "pinelands", rev: 1 })
    expect(retained(w.hub)["tommy/tommy-01/meeting"]).toBeUndefined()
  })

  it("a meeting_loaded for another rev or meeting leaves the retained copy in place", async () => {
    const w = await pairedWorld({ deviceOnline: false })
    w.link.sendMeeting({ meeting: pinelands(), rules: defaultRules })
    await flush()
    const event = topicsFor("tommy-01").event
    w.siteRouter.publish(event, JSON.stringify({ ev: "meeting_loaded", meetingId: "pinelands", rev: 7 }))
    w.siteRouter.publish(event, JSON.stringify({ ev: "meeting_loaded", meetingId: "other", rev: 1 }))
    await flush()
    expect(w.link.sendState.kind).not.toBe("loaded")
    expect(retained(w.hub)["tommy/tommy-01/meeting"]).toContain('"rev":1')
  })

  it("still clears the retained copy after the site was reloaded while waiting", async () => {
    const w = await pairedWorld({ deviceOnline: false })
    w.link.sendMeeting({ meeting: pinelands(), rules: defaultRules })
    w.link.close()
    const reloaded = w.makeLink(paired)
    expect(reloaded.sendState).toMatchObject({ kind: "sending", rev: 1 })
    reloaded.start()
    await w.startDevice()
    await flush()
    expect(reloaded.sendState).toMatchObject({ kind: "loaded", rev: 1 })
    expect(retained(w.hub)["tommy/tommy-01/meeting"]).toBeUndefined()
  })

  it("online but silent: a clear message after 10 s (here 50 ms)", async () => {
    const w = await pairedWorld({ deviceOnline: false })
    w.siteRouter.publish(topicsFor("tommy-01").status, "online", true)
    await flush()
    w.link.sendMeeting({ meeting: pinelands(), rules: defaultRules })
    await wait(80)
    expect(sendStateText(w.link.sendState)).toBe("Tommy did not answer within 10 s. Check that it is on and connected, then send again.")
  })

  it("a refused programme says why and does not stay on the broker", async () => {
    const w = await pairedWorld()
    const stranger = w.makeLink({ ...paired, token: "0".repeat(32) })
    stranger.start()
    stranger.sendMeeting({ meeting: pinelands(), rules: defaultRules })
    await flush()
    expect(sendStateText(stranger.sendState)).toBe("Tommy does not recognise this browser any more. Pair it again on the Device page.")
    expect(retained(w.hub)["tommy/tommy-01/meeting"]).toBeUndefined()
    expect(w.device.programme).toBeUndefined()
  })

  it("Tommy re-acknowledges the same rev and refuses an older one", async () => {
    const w = await pairedWorld()
    w.link.sendMeeting({ meeting: pinelands(), rules: defaultRules })
    await flush()
    const first = { ...w.device.programme! }
    w.link.sendMeeting({ meeting: pinelands(), rules: defaultRules })
    await flush()
    const events: string[] = []
    w.siteRouter.listen(topicsFor("tommy-01").event, (_, p) => events.push(new TextDecoder().decode(p)))
    w.siteRouter.publish(topicsFor("tommy-01").meeting, JSON.stringify(w.device.programme))
    w.siteRouter.publish(topicsFor("tommy-01").meeting, JSON.stringify(first))
    await flush()
    expect(events.map(e => JSON.parse(e))).toEqual([
      { ev: "meeting_loaded", meetingId: "pinelands", rev: 2 },
      { ev: "error", code: "stale_rev", meetingId: "pinelands", rev: 1 },
    ])
  })

  it("never swaps the programme during a speech: applies it after Stop", async () => {
    const w = await pairedWorld()
    w.link.sendMeeting({ meeting: pinelands(), rules: defaultRules })
    await flush()
    const first = w.device.programme!.items[0].id
    w.device.select(first)
    w.device.press("start")
    const changed = pinelands()
    changed.segments.find(s => s.kind === "prepared_speeches")!.items[0].personName = "Renamed"
    w.link.sendMeeting({ meeting: changed, rules: defaultRules })
    await flush()
    expect(w.link.sendState).toMatchObject({ kind: "loaded", rev: 2 })
    expect(w.device.programme?.rev).toBe(1)
    expect(w.device.pending?.rev).toBe(2)
    w.advance(330_000)
    w.device.press("stop")
    expect(w.device.programme?.rev).toBe(2)
    expect(w.device.programme?.items[0].person).toBe("Renamed")
  })
})

describe("results", () => {
  it("a speech timed on Tommy is saved on the site, then acknowledged, and leaves Tommy's queue", async () => {
    const w = await pairedWorld()
    w.link.sendMeeting({ meeting: pinelands(), rules: defaultRules })
    await flush()
    const speech = w.device.programme!.items[0]
    w.device.select(speech.id)
    expect(w.device.press("start")).toBe(true)
    expect(w.device.press("start")).toBe(false) // a double tap records nothing
    w.advance(5 * 60_000)
    expect(w.device.items()[0]).toMatchObject({ signal: "green", elapsedMs: 300_000 })
    w.advance(65_000)
    expect(w.device.items()[0].signal).toBe("amber")
    w.device.press("stop")
    await flush()
    expect(w.imported).toHaveLength(1)
    expect(w.imported[0]).toMatchObject({
      v: 1,
      type: "result",
      meetingId: "pinelands",
      itemId: speech.id,
      elapsedMs: 365_000,
      signalReached: "amber",
      seq: 1,
      clock: "epoch",
    })
    expect(w.device.queue).toEqual([])
  })

  it("a result the site could not save is not acknowledged: Tommy keeps it and sends it again on reconnect", async () => {
    const w = await pairedWorld()
    w.link.sendMeeting({ meeting: pinelands(), rules: defaultRules })
    await flush()
    w.setOutcome({ kind: "conflict", reason: "already timed" })
    w.device.select(w.device.programme!.items[0].id)
    w.device.press("start")
    w.advance(1000)
    w.device.press("stop")
    await flush()
    expect(w.device.queue).toHaveLength(1)

    w.setOutcome({ kind: "duplicate" })
    w.deviceRouter.transport.close()
    w.deviceRouter.transport.connect()
    await flush()
    expect(w.imported).toHaveLength(2)
    expect(w.device.queue).toEqual([])
  })

  it("Tommy ignores commands without a paired token and answers ping", async () => {
    const w = await pairedWorld()
    const events: string[] = []
    w.siteRouter.listen(topicsFor("tommy-01").event, (_, p) => events.push(new TextDecoder().decode(p)))
    w.siteRouter.publish(topicsFor("tommy-01").cmd, command("0".repeat(32), "ping"))
    w.siteRouter.publish(topicsFor("tommy-01").cmd, command(token, "ping"))
    await flush()
    expect(events).toEqual(['{"ev":"pong"}'])
  })
})

describe("phase 4: pairing by QR code", () => {
  it("the device's QR link carries the code and the id; the site pairs with exactly that Tommy", async () => {
    const other = await world()
    expect(await pairWithDevice(other.siteRouter, "482913", { browserName: "x", now: () => 0, settleMs: 0, expectedId: "tommy-02" })).toMatchObject({
      ok: false,
      reason: expect.stringMatching(/another Tommy/),
    })
    const w = await world()
    const link = parsePairQuery(new URLSearchParams(w.device.pairLink()!.split("?")[1]))
    expect(link).toEqual({ code: "482913", id: "tommy-01" })
    expect(await pairWithDevice(w.siteRouter, link!.code, { browserName: "x", now: () => 0, settleMs: 0, expectedId: link!.id })).toMatchObject({ ok: true })
    expect(w.device.pairLink()).toBeUndefined() // paired: no code, no QR code
  })
})

describe("phase 4: changes made on Tommy", () => {
  it("skip, move and + Guest reach the site and are acknowledged; Tommy stops resending them", async () => {
    const w = await pairedWorld()
    const meeting = pinelands()
    meeting.segments.push({ id: "tt", kind: "table_topics", items: [] })
    w.link.sendMeeting({ meeting, rules: defaultRules })
    await flush()
    const speakers = w.device.programme!.items.filter(i => i.role === "Speaker")
    expect(w.device.skip(speakers[0].id)).toBe(true)
    expect(w.device.skip(speakers[0].id)).toBe(false) // already skipped
    expect(w.device.moveLater(speakers[1].id)).toBe(true)
    const guest = w.device.addGuest()
    await flush()
    expect(w.agenda.map(e => e.op)).toEqual(["skip", "move", "guest"])
    expect(w.agenda[2]).toMatchObject({ itemId: guest, name: expect.stringMatching(/^Guest \d+$/) })
    expect(w.device.outbox).toEqual([])
    expect(w.device.items().find(i => i.id === speakers[0].id)?.skipped).toBe(true)
    // A skipped speaker cannot be timed.
    w.device.select(speakers[0].id)
    expect(w.device.press("start")).toBe(false)
  })

  it("while the site is away, changes wait in the outbox and are resent on reconnect", async () => {
    const w = await pairedWorld()
    w.link.sendMeeting({ meeting: pinelands(), rules: defaultRules })
    await flush()
    w.link.close()
    w.device.skip(w.device.programme!.items[0].id)
    await flush()
    expect(w.device.outbox).toHaveLength(1)
    w.link.start()
    w.deviceRouter.transport.close()
    w.deviceRouter.transport.connect()
    await flush()
    expect(w.device.outbox).toEqual([])
  })
})

describe("phase 4: the device before and during the meeting", () => {
  it("connection light: blue while waiting, one white turn when the programme arrives, never during a speech", async () => {
    const w = await pairedWorld()
    expect(w.device.connectionLight(true)).toBe("waiting")
    expect(w.device.connectionLight(false)).toBe("off")
    w.link.sendMeeting({ meeting: pinelands(), rules: defaultRules, title: "Pinelands" })
    await flush()
    expect(w.device.connectionLight(true)).toBe("received")
    expect(w.device.welcome()).toBe("Good evening · Pinelands · 3 speakers · Ready")
    w.advance(3000)
    expect(w.device.connectionLight(true)).toBe("off")
    w.device.press("start")
    expect(w.device.connectionLight(true)).toBe("off")
    expect(lightText("online", w.link.sendState)).toMatch(/white/)
    expect(lightText("online", { kind: "idle" })).toMatch(/blue/)
    expect(lightText("offline", { kind: "idle" })).toBeUndefined()
  })

  it("Ready for tonight: LED test green, amber, red, then the state in words; not during a speech", async () => {
    const w = await pairedWorld()
    expect(w.device.readyCheck(true)).toBeUndefined()
    expect(w.device.startReadyCheck()).toBe(true)
    const leds = [0, 1000, 2000, 3000].map(step => {
      if (step) w.advance(1000)
      return w.device.readyCheck(true)?.led
    })
    expect(leds).toEqual(["green", "amber", "red", undefined])
    expect(w.device.readyCheck(true)?.lines).toEqual(["Battery: mains power (simulator)", "Wi-Fi: connected", "Programme: none yet"])
  })

  it("rehearsal without a programme: preset range, nothing sent to the site; gone once a programme arrives", async () => {
    const w = await pairedWorld()
    expect(w.device.startRehearsal("5-7")).toBe(true)
    expect(w.device.items()).toEqual([expect.objectContaining({ id: "rehearsal", range: "5:00 to 7:00" })])
    w.device.press("start")
    w.advance(280_000)
    expect(w.device.items()[0].next).toEqual({ signal: "green", inMs: 20_000 })
    w.device.press("stop")
    await flush()
    expect(w.imported).toEqual([])
    expect(w.device.queue).toEqual([])
    w.link.sendMeeting({ meeting: pinelands(), rules: defaultRules })
    await flush()
    expect(w.device.rehearsal).toBeUndefined()
    expect(w.device.startRehearsal("1-2")).toBe(false)
  })

  it("results by QR code: the links decode to exactly the results Tommy sent", async () => {
    const w = await pairedWorld()
    w.link.sendMeeting({ meeting: pinelands(), rules: defaultRules })
    await flush()
    for (const item of w.device.programme!.items.filter(i => i.role === "Speaker").slice(0, 2)) {
      w.device.select(item.id)
      w.device.press("start")
      w.advance(301_000)
      w.device.press("stop")
    }
    await flush()
    const links = await w.device.resultsLinks()
    expect(links[0]).toMatch(/^https:\/\/tommy-21n\.pages\.dev\/#\/import\?d=/)
    const decoded = await decodeResults(links.map(link => parseImportQuery(new URLSearchParams(link.split("?")[1]))!))
    expect(decoded?.results).toEqual(w.imported)
  })
})
