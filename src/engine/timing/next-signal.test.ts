import { describe, expect, it } from "vitest"
import type { TimingProfile } from "../../domain"
import { nextSignal } from "./signal"

const speech: TimingProfile = { green: 300, amber: 360, red: 420, graceSeconds: 30, disqualifyEnabled: false }

describe('nextSignal (Timer\'s screen only: "Amber in 0:20")', () => {
  it("gives the next signal and how long until it", () => {
    expect(nextSignal(0, speech)).toEqual({ signal: "green", inMs: 300_000 })
    expect(nextSignal(340_000, speech)).toEqual({ signal: "amber", inMs: 20_000 })
    expect(nextSignal(400_000, speech)).toEqual({ signal: "red", inMs: 20_000 })
    expect(nextSignal(420_000, speech)).toEqual({ signal: "overtime", inMs: 30_001 })
  })
  it("red only: red then overtime; exceed: red one millisecond after the red time; then nothing", () => {
    expect(nextSignal(0, { ...speech, redOnly: true })?.signal).toBe("red")
    expect(nextSignal(410_000, { ...speech, redAt: "exceed" })).toEqual({ signal: "red", inMs: 10_001 })
    expect(nextSignal(460_000, speech)).toBeUndefined()
  })
})
