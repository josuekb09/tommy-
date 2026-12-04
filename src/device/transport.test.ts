import { describe, expect, it } from "vitest"
import { createMemoryHub, createRouter } from "./transport"

const flush = () => new Promise(resolve => setTimeout(resolve, 0))
const text = (bytes: Uint8Array) => new TextDecoder().decode(bytes)

async function connected(hub: ReturnType<typeof createMemoryHub>) {
  const router = createRouter(hub.bus())
  const received: [string, string, boolean][] = []
  router.transport.connect()
  await flush()
  return { router, received, listen: (filter: string) => router.listen(filter, (topic, payload, retain) => received.push([topic, text(payload), retain])) }
}

describe("local bus (the broker stand-in)", () => {
  it("delivers between connections, with + and # filters", async () => {
    const hub = createMemoryHub()
    const a = await connected(hub)
    const b = await connected(hub)
    b.listen("tommy/+/event")
    b.listen("tommy/x/#")
    a.router.publish("tommy/x/event", "hi")
    a.router.publish("tommy/y/result", "no")
    await flush()
    expect(b.received).toEqual([
      ["tommy/x/event", "hi", false],
      ["tommy/x/event", "hi", false],
    ])
  })

  it("keeps a retained message for later subscribers, and an empty retained payload deletes it", async () => {
    const hub = createMemoryHub()
    const site = await connected(hub)
    site.router.publish("tommy/d/meeting", '{"rev":1}', true)
    const device = await connected(hub)
    device.listen("tommy/d/meeting")
    expect(device.received).toEqual([["tommy/d/meeting", '{"rev":1}', true]])

    site.router.publish("tommy/d/meeting", "", true)
    await flush()
    // Current subscribers see the empty payload, as with MQTT; nobody gets the programme afterwards.
    expect(device.received.at(-1)).toEqual(["tommy/d/meeting", "", false])
    const late = await connected(hub)
    late.listen("tommy/d/meeting")
    expect(late.received).toEqual([])
    expect(hub.store.getItem("tommy.bus.retained")).toBe("{}")
  })

  it("refuses to publish before connecting or after closing", async () => {
    const hub = createMemoryHub()
    const router = createRouter(hub.bus())
    expect(router.publish("t", "x")).toBe(false)
    router.transport.connect()
    await flush()
    expect(router.status).toBe("connected")
    router.transport.close()
    expect(router.publish("t", "x")).toBe(false)
  })
})
