import { describe, expect, it } from "vitest"
import { connectPacket, encodeLength, publishPacket, readPackets, subscribePacket, topicMatches } from "./mqtt"

describe("MQTT packets", () => {
  it("encodes the remaining length like the spec examples", () => {
    expect(encodeLength(0)).toEqual([0])
    expect(encodeLength(127)).toEqual([0x7f])
    expect(encodeLength(128)).toEqual([0x80, 0x01])
    expect(encodeLength(16_383)).toEqual([0xff, 0x7f])
    expect(encodeLength(2_097_152)).toEqual([0x80, 0x80, 0x80, 0x01])
  })

  it("builds CONNECT with clean session, username and password", () => {
    const p = connectPacket("web", "user", "pw", 30)
    expect(p[0]).toBe(0x10)
    // body: "MQTT" (6) + level (1) + flags (1) + keep-alive (2) + id (5) + user (6) + password (4)
    expect(p[1]).toBe(25)
    expect(Array.from(p.subarray(2, 8))).toEqual([0, 4, 77, 81, 84, 84])
    expect(p[8]).toBe(4)
    expect(p[9]).toBe(0xc2)
    expect(p[11]).toBe(30)
  })

  it("builds SUBSCRIBE with QoS 0 for every topic", () => {
    const p = subscribePacket(7, ["a/b"])
    expect(Array.from(p)).toEqual([0x82, 8, 0, 7, 0, 3, 97, 47, 98, 0])
  })

  it("round-trips PUBLISH, also split across several chunks", () => {
    const big = new Uint8Array(40_000).map((_, i) => i % 251)
    const p = publishPacket("tommy/x/screen", big)
    const first = readPackets(p.subarray(0, 1000))
    expect(first.packets).toHaveLength(0)
    const all = readPackets(p)
    expect(all.rest).toHaveLength(0)
    const [msg] = all.packets
    expect(msg.type).toBe("publish")
    if (msg.type === "publish") {
      expect(msg.topic).toBe("tommy/x/screen")
      expect(msg.payload).toEqual(big)
      expect(msg.retain).toBe(false)
    }
  })

  it("reads CONNACK codes and several packets in one chunk", () => {
    const data = new Uint8Array([0x20, 2, 0, 4, 0xd0, 0, ...publishPacket("t", "hi", true)])
    const { packets } = readPackets(data)
    expect(packets.map(p => p.type)).toEqual(["connack", "pingresp", "publish"])
    expect(packets[0]).toEqual({ type: "connack", code: 4 })
    expect(packets[2]).toMatchObject({ topic: "t", retain: true })
  })

  it("matches topic filters with wildcards", () => {
    expect(topicMatches("tommy/+/state", "tommy/tommy-01/state")).toBe(true)
    expect(topicMatches("tommy/#", "tommy/a/b/c")).toBe(true)
    expect(topicMatches("tommy/a/state", "tommy/a/screen")).toBe(false)
    expect(topicMatches("tommy/a", "tommy/a/b")).toBe(false)
  })
})
