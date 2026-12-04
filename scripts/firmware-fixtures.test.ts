import { readFileSync, writeFileSync } from "node:fs"
import { describe, expect, it } from "vitest"
import type { Meeting } from "../src/domain"
import { buildDraft, draftToSegments } from "../src/engine/import/build"
import type { RawAgenda } from "../src/engine/import/extraction"
import { capeTownSample, pinelandsSample, toastedSample } from "../src/engine/import/samples"
import { defaultRules } from "../src/engine/profiles"
import { encodeProgramme, programmeFromMeeting } from "../src/device/protocol"

/**
 * The firmware's native tests (firmware/test/test_protocol) parse the programmes
 * the site really sends for the three fixture agendas. This test keeps those
 * files equal to programmeFromMeeting's output. To refresh them after a protocol
 * change: UPDATE_FIRMWARE_FIXTURES=1 npx vitest run scripts/firmware-fixtures.test.ts
 */

const FIXTURE_TOKEN = "fixture-token-0123456789abcdef"

function meetingFrom(raw: RawAgenda, id: string): Meeting {
  let n = 0
  const segments = draftToSegments(buildDraft(raw, { rules: defaultRules }), () => `${id}-${n++}`)
  return { id, date: raw.meeting.date ?? "2026-10-15", segments, status: "draft", createdAt: 0, updatedAt: 0 }
}

const fixtures: [string, RawAgenda][] = [
  ["toasted", toastedSample],
  ["capetown", capeTownSample],
  ["pinelands", pinelandsSample],
]

describe("firmware programme fixtures", () => {
  for (const [name, raw] of fixtures) {
    it(`firmware/test/fixtures/programme-${name}.json is what the site sends`, () => {
      const programme = programmeFromMeeting(meetingFrom(raw, name), defaultRules, 1, { token: FIXTURE_TOKEN, sentAt: 1_760_000_000_000 })
      const encoded = encodeProgramme(programme)
      if (!encoded.ok) throw new Error(encoded.reason)
      const path = `firmware/test/fixtures/programme-${name}.json`
      if (process.env.UPDATE_FIRMWARE_FIXTURES) writeFileSync(path, `${encoded.json}\n`)
      expect(readFileSync(path, "utf8")).toBe(`${encoded.json}\n`)
    })
  }
})
