import { describe, expect, it } from "vitest"
import type { Meeting } from "../domain"
import { command, topicsFor, type PairedDevice } from "../cloud/devices"
import { buildDraft, draftToSegments } from "../engine/import/build"
import { pinelandsSample } from "../engine/import/samples"
import { defaultRules } from "../engine/profiles"
import { DeviceLink, sendStateText } from "./link"
import { pairWithDevice } from "./pairing"
import type { DeviceResult, ImportOutcome } from "./protocol"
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
    })
  return {
    hub,
    device,
    deviceRouter,
    siteRouter,
    startDevice,
    imported,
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
