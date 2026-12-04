// @vitest-environment jsdom
import { beforeEach, describe, expect, it } from "vitest"
import {
  browserName,
  brokerUrl,
  cleanHost,
  isSupportedBroker,
  command,
  isValidHost,
  loadBroker,
  loadDevices,
  newToken,
  pairCode,
  pairTopic,
  parseJson,
  announceSchema,
  saveBroker,
  saveDevices,
  topicsFor,
  upsertDevice,
} from "./devices"

beforeEach(() => localStorage.clear())

describe("cloud devices", () => {
  it("accepts a broker address in any common form", () => {
    expect(cleanHost("wss://ABC.s1.eu.hivemq.cloud:8884/mqtt")).toBe("abc.s1.eu.hivemq.cloud")
    expect(cleanHost(" abc.s1.eu.hivemq.cloud ")).toBe("abc.s1.eu.hivemq.cloud")
    expect(isValidHost("abc.s1.eu.hivemq.cloud")).toBe(true)
    expect(isValidHost("not a host")).toBe(false)
    expect(isValidHost("localhost")).toBe(false)
  })

  it("picks the secure WebSocket port from the broker: EMQX 8084, HiveMQ 8884", () => {
    const login = { username: "u", password: "p" }
    expect(brokerUrl({ host: "g17bcdbe.aka.eu-central-1.emqxsl.com", ...login })).toBe("wss://g17bcdbe.aka.eu-central-1.emqxsl.com:8084/mqtt")
    expect(brokerUrl({ host: "abc.s1.eu.hivemq.cloud", ...login })).toBe("wss://abc.s1.eu.hivemq.cloud:8884/mqtt")
    expect(cleanHost("wss://G17BCDBE.aka.eu-central-1.emqxsl.com:8084/mqtt")).toBe("g17bcdbe.aka.eu-central-1.emqxsl.com")
    expect(isSupportedBroker("g17bcdbe.aka.eu-central-1.emqxsl.com")).toBe(true)
    expect(isSupportedBroker("abc.s1.eu.hivemq.cloud")).toBe(true)
    // Any other broker is blocked by the CSP (public/_headers), so the page refuses it in words.
    expect(isSupportedBroker("broker.example.com")).toBe(false)
    expect(isSupportedBroker("emqxsl.com.evil.example")).toBe(false)
  })

  it("keeps the broker login and the devices in this browser only, and survives bad data", () => {
    saveBroker({ host: "abc.hivemq.cloud", username: "u", password: "p" })
    expect(loadBroker()).toEqual({ host: "abc.hivemq.cloud", username: "u", password: "p" })
    saveBroker(undefined)
    expect(loadBroker()).toBeUndefined()
    localStorage.setItem("tommy.cloud.devices", "{not json")
    expect(loadDevices()).toEqual([])
    const d = { id: "tommy-01", name: "Tommy tommy-01", token: newToken(), pairedAt: 1 }
    saveDevices(upsertDevice([], d))
    expect(loadDevices()).toEqual([d])
  })

  it("replaces a device that pairs again and puts it first", () => {
    const a = { id: "a", name: "A", token: "x".repeat(32), pairedAt: 1 }
    const b = { id: "b", name: "B", token: "y".repeat(32), pairedAt: 2 }
    const a2 = { ...a, token: "z".repeat(32), pairedAt: 3 }
    expect(upsertDevice([a, b], a2)).toEqual([a2, b])
  })

  it("makes random 32-character tokens", () => {
    const t = newToken()
    expect(t).toMatch(/^[0-9a-f]{32}$/)
    expect(newToken()).not.toBe(t)
  })

  it("reads a 6-digit pairing code with spaces or a dash", () => {
    expect(pairCode("482 913")).toBe("482913")
    expect(pairCode("482-913")).toBe("482913")
    expect(pairCode("48291")).toBeNull()
    expect(pairCode("abcdef")).toBeNull()
  })

  it("puts the token in every command", () => {
    expect(JSON.parse(command("tok123456789", "ping"))).toEqual({ v: 1, cmd: "ping", tok: "tok123456789" })
    expect(JSON.parse(command("tok123456789", "pair", { code: "482913" }))).toEqual({ v: 1, cmd: "pair", val: { code: "482913" }, tok: "tok123456789" })
  })

  it("names the device link topics", () => {
    expect(topicsFor("tommy-01")).toEqual({
      meeting: "tommy/tommy-01/meeting",
      cmd: "tommy/tommy-01/cmd",
      event: "tommy/tommy-01/event",
      result: "tommy/tommy-01/result",
      status: "tommy/tommy-01/status",
    })
    expect(pairTopic("482913")).toBe("tommy/pair/482913")
  })

  it("reads a pairing announcement and ignores anything else", () => {
    const bytes = (value: unknown) => new TextEncoder().encode(typeof value === "string" ? value : JSON.stringify(value))
    expect(parseJson(announceSchema, bytes({ id: "tommy-01", name: "Tommy", fw: "1.0" }))).toEqual({ id: "tommy-01", name: "Tommy", fw: "1.0" })
    expect(parseJson(announceSchema, bytes({ id: "../etc" }))).toBeUndefined()
    expect(parseJson(announceSchema, bytes("nope"))).toBeUndefined()
  })

  it("names the browser for the device's paired list", () => {
    expect(browserName("Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/140.0 Safari/537.36")).toBe("Chrome on Windows")
    expect(browserName("Mozilla/5.0 (iPhone; CPU iPhone OS 18_0 like Mac OS X) AppleWebKit/605.1.15 Version/18.0 Mobile/15E148 Safari/604.1")).toBe(
      "Safari on iPhone",
    )
  })
})
