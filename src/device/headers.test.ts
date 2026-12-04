import { describe, expect, it } from "vitest"
import headers from "../../public/_headers?raw"

const csp = headers.match(/Content-Security-Policy:\s*(.+)/)?.[1] ?? ""
const directive = (name: string): string[] =>
  csp
    .split(";")
    .map((part: string) => part.trim().split(/\s+/))
    .find(([key]) => key === name)
    ?.slice(1) ?? []

describe("Content-Security-Policy for the device link", () => {
  it("lets the page reach the EMQX or HiveMQ broker over secure WebSocket, and nothing else outside the site", () => {
    expect(directive("connect-src")).toEqual(["'self'", "wss://*.emqxsl.com:8084", "wss://*.hivemq.cloud:8884"])
  })

  it("keeps every other source on the site's own origin", () => {
    expect(directive("default-src")).toEqual(["'self'"])
    expect(directive("script-src")).toEqual(["'self'"])
  })
})
