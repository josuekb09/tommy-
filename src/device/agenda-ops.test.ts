import { describe, expect, it } from "vitest"
import type { Meeting } from "../domain"
import { buildDraft, draftToSegments } from "../engine/import/build"
import { pinelandsSample } from "../engine/import/samples"
import { defaultRules } from "../engine/profiles"
import { applyAgendaEvent } from "./agenda-ops"
import type { AgendaEvent } from "./protocol"

function pinelands(): Meeting {
  let n = 0
  const segments = draftToSegments(buildDraft(pinelandsSample, { rules: defaultRules }), () => `p-${n++}`)
  return { id: "pinelands", date: "2026-10-15", segments, status: "draft", createdAt: 0, updatedAt: 0 }
}
const options = { rules: defaultRules, newId: () => "new-seg" }
const event = (change: Pick<AgendaEvent, "op" | "itemId" | "after" | "name">, seq = 1): AgendaEvent => ({
  ev: "agenda",
  meetingId: "pinelands",
  seq,
  ...change,
})
const speakers = (meeting: Meeting) =>
  meeting.segments
    .find(s => s.items.some(i => i.role === "Speaker"))!
    .items.filter(i => i.role === "Speaker")
    .sort((a, b) => a.order - b.order)
    .map(i => i.id)

describe("changes made on Tommy", () => {
  it("skip marks the item, and applying it twice changes nothing more", () => {
    const meeting = pinelands()
    const [first] = speakers(meeting)
    const once = applyAgendaEvent(meeting, event({ op: "skip", itemId: first }), options)!
    expect(once.segments.flatMap(s => s.items).find(i => i.id === first)?.skipped).toBe(true)
    expect(applyAgendaEvent(once, event({ op: "skip", itemId: first }), options)).toBe(once)
  })

  it("move puts the item right after another one of its segment, idempotently", () => {
    const meeting = pinelands()
    const [a, b, c] = speakers(meeting)
    const moved = applyAgendaEvent(meeting, event({ op: "move", itemId: a, after: b }), options)!
    expect(speakers(moved)).toEqual([b, a, c])
    expect(speakers(applyAgendaEvent(moved, event({ op: "move", itemId: a, after: b }), options)!)).toEqual([b, a, c])
    expect(speakers(applyAgendaEvent(moved, event({ op: "move", itemId: a, after: null }), options)!)[0]).toBe(a)
  })

  it("+ Guest adds a Table Topics guest once, with the meeting's Table Topics timing", () => {
    const meeting = pinelands()
    const added = applyAgendaEvent(meeting, event({ op: "guest", itemId: "tt-guest-1", name: "Guest 1" }), options)!
    const tt = added.segments.find(s => s.kind === "table_topics")!
    const guest = tt.items.find(i => i.id === "tt-guest-1")
    expect(guest).toMatchObject({ role: "TableTopicsSpeaker", personName: "Guest 1", guest: true })
    expect(guest?.timing).toBeDefined()
    expect(applyAgendaEvent(added, event({ op: "guest", itemId: "tt-guest-1", name: "Guest 1" }), options)).toBe(added)
  })

  it("an unknown item is not applied (so it is not acknowledged)", () => {
    expect(applyAgendaEvent(pinelands(), event({ op: "skip", itemId: "nope" }), options)).toBeUndefined()
  })
})
