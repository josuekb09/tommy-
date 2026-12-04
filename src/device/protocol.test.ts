import { describe, expect, it } from "vitest"
import type { ClubRules, Meeting, TimingAction, TimingProfile } from "../domain"
import { isTimed } from "../domain"
import { orderedItems } from "../engine/agenda"
import { buildDraft, draftToSegments } from "../engine/import/build"
import type { RawAgenda } from "../engine/import/extraction"
import { capeTownSample, pinelandsSample, toastedSample } from "../engine/import/samples"
import { defaultRules } from "../engine/profiles"
import {
  MAX_PROGRAMME_BYTES,
  deviceEventSchema,
  encodeProgramme,
  fromShortProfile,
  programmeFromMeeting,
  programmeSchema,
  recordFromResult,
  resultSchema,
  toShortProfile,
  type DeviceResult,
} from "./protocol"

const token = "a".repeat(32)
const options = { token, sentAt: 1_760_000_000_000 }

function meetingFrom(raw: RawAgenda, id: string, rules: ClubRules = defaultRules): Meeting {
  let n = 0
  const segments = draftToSegments(buildDraft(raw, { rules }), () => `${id}-${n++}`)
  return { id, date: raw.meeting.date ?? "2026-10-15", segments, status: "draft", createdAt: 0, updatedAt: 0 }
}

const speakers = (meeting: Meeting, rules = defaultRules) => programmeFromMeeting(meeting, rules, 1, options).items.filter(item => item.role === "Speaker")
const thresholds = (p: { green: number; amber: number; red: number }) => [p.green, p.amber, p.red]

describe("programmeFromMeeting on the real agendas", () => {
  it("Pinelands: 3 speeches of 5 to 7 minutes and their 3 evaluations, no Table Topics", () => {
    const meeting = meetingFrom(pinelandsSample, "pinelands")
    const programme = programmeFromMeeting(meeting, defaultRules, 1, options)
    expect(speakers(meeting).map(s => [s.person, ...thresholds(s.p)])).toEqual([
      ["May Khine Kyaw", 300, 360, 420],
      ["Christen O'Reilly", 300, 360, 420],
      ["Lizo Ncapai", 300, 360, 420],
    ])
    expect(programme.items.filter(i => i.role === "Evaluator").map(i => thresholds(i.p))).toEqual([
      [120, 150, 180],
      [120, 150, 180],
      [120, 150, 180],
    ])
    const first = programme.items[0]
    expect(first).toMatchObject({ seg: "prepared_speeches", label: "Speech", range: "5:00 to 7:00", p: { grace: 30, dq: false } })
    expect(programme.tableTopics).toBeUndefined()
    expect(programme).toMatchObject({ v: 1, type: "meeting", meetingId: "pinelands", rev: 1, tok: token, contest: false })
    expect(programmeSchema.safeParse(programme).success).toBe(true)
  })

  it("Cape Town: 5 speakers, the first 4 to 6 minutes and the others 5 to 7", () => {
    const list = speakers(meetingFrom(capeTownSample, "capetown"))
    expect(list.map(s => thresholds(s.p))).toEqual([
      [240, 300, 360],
      [300, 360, 420],
      [300, 360, 420],
      [300, 360, 420],
      [300, 360, 420],
    ])
  })

  it("ToastED: every timed slot over both pages, and Table Topics timing without grace", () => {
    const meeting = meetingFrom(toastedSample, "toasted")
    const programme = programmeFromMeeting(meeting, defaultRules, 1, options)
    expect(programme.items.map(i => i.id)).toEqual(
      orderedItems(meeting)
        .filter(isTimed)
        .map(i => i.id),
    )
    expect(speakers(meeting).map(s => s.range)).toEqual(["4:00 to 6:00", "5:00 to 7:00", "5:00 to 7:00"])
    expect(programme.tableTopics).toEqual({ p: { green: 60, amber: 90, red: 120, grace: 0, dq: false } })
  })

  it("stays under 16 KB for all three agendas", () => {
    for (const [raw, id] of [
      [toastedSample, "toasted"],
      [capeTownSample, "capetown"],
      [pinelandsSample, "pinelands"],
    ] as const) {
      const encoded = encodeProgramme(programmeFromMeeting(meetingFrom(raw, id), defaultRules, 3, options))
      expect(encoded.ok).toBe(true)
      if (encoded.ok) expect(encoded.bytes).toBeLessThan(MAX_PROGRAMME_BYTES)
    }
  })
})

describe("what is sent", () => {
  it("leaves out agenda lines that are not timed", () => {
    const meeting = meetingFrom(pinelandsSample, "pinelands")
    const untimed = orderedItems(meeting).filter(item => !isTimed(item))
    expect(untimed.length).toBeGreaterThan(0)
    // The Timer also marks the second speech as not timed.
    const second = meeting.segments.flatMap(s => s.items).find(i => i.personName === "Christen O' Reilly" || i.personName === "Christen O'Reilly")!
    second.timed = false
    const ids = programmeFromMeeting(meeting, defaultRules, 1, options).items.map(i => i.id)
    for (const item of [...untimed, second]) expect(ids).not.toContain(item.id)
    expect(ids).toHaveLength(5)
  })

  it("contest mode: flags the programme, disqualifies outside the window, and keeps names out of what the front screen shows", () => {
    const rules = { ...defaultRules, contestMode: true }
    const programme = programmeFromMeeting(meetingFrom(pinelandsSample, "pinelands", rules), rules, 1, options)
    expect(programme.contest).toBe(true)
    expect(programme.items.every(i => i.p.dq)).toBe(true)
    // The person is there for the Timer's screen only; label and range never carry it.
    for (const item of programme.items) {
      expect(item.person).toBeTruthy()
      expect(item.label).not.toContain(item.person!)
      expect(item.range).not.toContain(item.person!)
    }
  })

  it("applies the club rules the way the site does, even to an item timed with older rules", () => {
    const meeting = meetingFrom(pinelandsSample, "pinelands")
    meeting.segments
      .flatMap(s => s.items)
      .filter(i => i.role === "Speaker")
      .forEach(i => (i.timing = { ...i.timing, graceSeconds: 99 }))
    const rules: ClubRules = { ...defaultRules, graceEnabled: false, amberRule: "beforeRed", amberBeforeRedSeconds: 30, redAt: "exceed", overtime: "never" }
    const [first] = speakers(meeting, rules)
    expect(first.p).toEqual({ green: 300, amber: 390, red: 420, grace: 0, dq: false, redAt: "exceed", overtime: "never" })
  })

  it("refuses a programme over 16 KB with a reason the Timer can act on", () => {
    const meeting = meetingFrom(pinelandsSample, "pinelands")
    const speech = meeting.segments.flatMap(s => s.items).find(i => i.role === "Speaker")!
    const segment = meeting.segments.find(s => s.items.includes(speech))!
    segment.items = Array.from({ length: 70 }, (_, n) => ({ ...speech, id: `item-${n}-${"x".repeat(50)}`, order: n, personName: "N".repeat(80) }))
    const encoded = encodeProgramme(programmeFromMeeting(meeting, defaultRules, 1, options))
    expect(encoded).toEqual({ ok: false, reason: expect.stringMatching(/too big for Tommy .* limit is 16 KB/) })
  })

  it("refuses a programme that does not match the format", () => {
    const programme = programmeFromMeeting(meetingFrom(pinelandsSample, "pinelands"), defaultRules, 1, { ...options, token: "short" })
    expect(encodeProgramme(programme)).toMatchObject({ ok: false, reason: expect.stringContaining("not valid") })
  })

  it("short profiles round-trip every timing option", () => {
    const profiles: TimingProfile[] = [
      { green: 300, amber: 360, red: 420, graceSeconds: 30, disqualifyEnabled: false },
      { green: 60, amber: 90, red: 120, graceSeconds: 15, disqualifyEnabled: true, graceUnderSeconds: 0 },
      { green: 120, amber: 120, red: 120, graceSeconds: 0, disqualifyEnabled: false, redOnly: true, redAt: "exceed", overtime: "never" },
    ]
    for (const profile of profiles) expect(fromShortProfile(toShortProfile(profile))).toEqual(profile)
  })
})

describe("recordFromResult", () => {
  const profile: TimingProfile = { green: 300, amber: 360, red: 420, graceSeconds: 30, disqualifyEnabled: false }
  const t0 = 1_760_000_000_000
  const actions: TimingAction[] = [
    { type: "start", at: t0 },
    { type: "pause", at: t0 + 100_000 },
    { type: "resume", at: t0 + 110_000 },
    { type: "offset", at: t0 + 120_000, ms: 10_000 },
    { type: "stop", at: t0 + 380_000 },
  ]
  const result: DeviceResult = { v: 1, type: "result", meetingId: "m", itemId: "i", actions, elapsedMs: 380_000, signalReached: "amber", seq: 4 }

  it("rebuilds the record from the action log", () => {
    const out = recordFromResult(result, profile, { receivedAt: t0 + 400_000 })
    expect(out).toMatchObject({
      ok: true,
      agrees: true,
      record: { agendaItemId: "i", meetingId: "m", status: "stopped", elapsedMs: 380_000, signalReached: "amber", actions },
    })
  })

  it("trusts the log over the device's totals, and says they disagree", () => {
    const out = recordFromResult({ ...result, elapsedMs: 999, signalReached: "red" }, profile, { receivedAt: 0 })
    expect(out).toMatchObject({ ok: true, agrees: false, record: { elapsedMs: 380_000, signalReached: "amber" } })
  })

  it("keeps undo working as on the site", () => {
    const withUndo: TimingAction[] = [...actions.slice(0, 4), { type: "undo", at: t0 + 121_000 }, { type: "stop", at: t0 + 380_000 }]
    const out = recordFromResult({ ...result, actions: withUndo }, profile, { receivedAt: 0 })
    expect(out).toMatchObject({ ok: true, record: { elapsedMs: 370_000 } })
  })

  it("shifts a device-clock log so it ends when the result arrived", () => {
    const relative = actions.map(a => ({ ...a, at: a.at - t0 + 5_000 }))
    const out = recordFromResult({ ...result, actions: relative, clock: "device" }, profile, { receivedAt: t0 + 500_000 })
    expect(out.ok && [out.record.startedAt, out.record.stoppedAt, out.record.elapsedMs]).toEqual([t0 + 120_000, t0 + 500_000, 380_000])
  })

  it("refuses a log that does not replay, goes back in time, or was never stopped", () => {
    expect(recordFromResult({ ...result, actions: [{ type: "stop", at: t0 }] }, profile, { receivedAt: 0 })).toEqual({
      ok: false,
      reason: "Action 1 (stop) is not valid at that point, so the time cannot be trusted.",
    })
    expect(recordFromResult({ ...result, actions: [actions[0], { type: "stop", at: t0 - 1 }] }, profile, { receivedAt: 0 })).toMatchObject({
      ok: false,
      reason: expect.stringContaining("back in time"),
    })
    expect(recordFromResult({ ...result, actions: actions.slice(0, 3) }, profile, { receivedAt: 0 })).toEqual({
      ok: false,
      reason: "The speech was not stopped on the device.",
    })
  })
})

describe("message schemas", () => {
  it("reads device events and results, and refuses another protocol version", () => {
    expect(deviceEventSchema.parse({ ev: "meeting_loaded", meetingId: "m", rev: 3 })).toEqual({ ev: "meeting_loaded", meetingId: "m", rev: 3 })
    expect(deviceEventSchema.safeParse({ ev: "error", code: "bad_token" }).success).toBe(true)
    expect(deviceEventSchema.safeParse({ ev: "pong" }).success).toBe(true)
    expect(deviceEventSchema.safeParse({ ev: "weather" }).success).toBe(false)
    const result = { v: 1, type: "result", meetingId: "m", itemId: "i", actions: [{ type: "start", at: 1 }], elapsedMs: 0, signalReached: "none", seq: 0 }
    expect(resultSchema.safeParse(result).success).toBe(true)
    expect(resultSchema.safeParse({ ...result, v: 2 }).success).toBe(false)
    expect(resultSchema.safeParse({ ...result, actions: [{ type: "explode", at: 1 }] }).success).toBe(false)
  })
})
