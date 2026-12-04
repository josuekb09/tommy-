import "fake-indexeddb/auto"
import { afterEach, beforeEach, describe, expect, it } from "vitest"
import type { TimingAction } from "../domain"
import type { DeviceResult } from "../device/protocol"
import { defaultRules, profileFor } from "../engine/profiles"
import { TommyDB } from "./db"
import { createRepository, type Repository } from "./repository"

let db: TommyDB
let repo: Repository
let counter = 0
const t0 = 1_760_000_000_000
const speech = profileFor("Speaker", defaultRules)

beforeEach(() => {
  counter = 0
  db = new TommyDB(`test-${crypto.randomUUID()}`)
  repo = createRepository(db, { now: () => t0, ids: () => `id-${++counter}` })
})
afterEach(async () => {
  await db.delete()
})

async function setup() {
  const meeting = await repo.meetings.current()
  const item = await repo.meetings.addItem(meeting.id, "prepared_speeches", { role: "Speaker", personName: "Ada Lovelace", timing: speech })
  return { meeting, item }
}

const log = (stopAfterMs: number): TimingAction[] => [
  { type: "start", at: t0 },
  { type: "stop", at: t0 + stopAfterMs },
]
const resultFor = (meetingId: string, itemId: string, actions: TimingAction[], seq: number): DeviceResult => ({
  v: 1,
  type: "result",
  meetingId,
  itemId,
  actions,
  elapsedMs: actions.at(-1)!.at - t0,
  signalReached: "amber",
  seq,
})

describe("repo.records.importDeviceResult", () => {
  it("saves the time from Tommy with its origin, and the meeting goes live", async () => {
    const { meeting, item } = await setup()
    const outcome = await repo.records.importDeviceResult(resultFor(meeting.id, item.id, log(380_000), 1), "tommy-01", t0 + 400_000)
    expect(outcome).toMatchObject({ kind: "saved", agrees: true })
    expect(await repo.records.get(item.id)).toMatchObject({ status: "stopped", elapsedMs: 380_000, signalReached: "amber", device: { id: "tommy-01", seq: 1 } })
    expect((await db.meetings.get(meeting.id))?.status).toBe("live")
  })

  it("reports a resent result as a duplicate, so it is acknowledged again without writing", async () => {
    const { meeting, item } = await setup()
    const result = resultFor(meeting.id, item.id, log(380_000), 4)
    await repo.records.importDeviceResult(result, "tommy-01", t0)
    expect(await repo.records.importDeviceResult(result, "tommy-01", t0)).toEqual({ kind: "duplicate" })
    expect(await repo.records.importDeviceResult({ ...result, seq: 3 }, "tommy-01", t0)).toEqual({ kind: "duplicate" })
  })

  it("lets the same device extend its log (+10 s after Stop), and keeps the site's edits working on it", async () => {
    const { meeting, item } = await setup()
    await repo.records.importDeviceResult(resultFor(meeting.id, item.id, log(300_000), 1), "tommy-01", t0)
    const longer: TimingAction[] = [...log(300_000), { type: "offset", at: t0 + 305_000, ms: 10_000 }]
    expect(await repo.records.importDeviceResult(resultFor(meeting.id, item.id, longer, 2), "tommy-01", t0)).toMatchObject({ kind: "saved" })
    expect(await repo.records.get(item.id)).toMatchObject({ elapsedMs: 310_000, device: { seq: 2 } })
    const edited = await repo.records.append(meeting.id, item.id, { type: "edit", at: t0 + 600_000, ms: 312_000, reason: "Stopwatch check" })
    expect(edited).toMatchObject({ elapsedMs: 312_000, device: { id: "tommy-01", seq: 2 } })
  })

  it("never overwrites a time recorded on the site, nor a different log from the device", async () => {
    const { meeting, item } = await setup()
    await repo.records.append(meeting.id, item.id, { type: "start", at: t0 })
    await repo.records.append(meeting.id, item.id, { type: "stop", at: t0 + 200_000 })
    const outcome = await repo.records.importDeviceResult(resultFor(meeting.id, item.id, log(380_000), 1), "tommy-01", t0)
    expect(outcome).toEqual({
      kind: "conflict",
      reason: "Ada Lovelace already has a time recorded on this site. The time from Tommy was not saved, so nothing is overwritten.",
    })
    expect((await repo.records.get(item.id))?.elapsedMs).toBe(200_000)

    const other = await repo.meetings.addItem(meeting.id, "prepared_speeches", { role: "Speaker", personName: "Grace Hopper", timing: speech })
    await repo.records.importDeviceResult(resultFor(meeting.id, other.id, log(300_000), 1), "tommy-01", t0)
    const different = await repo.records.importDeviceResult(resultFor(meeting.id, other.id, log(100_000), 2), "tommy-01", t0)
    expect(different).toMatchObject({ kind: "conflict", reason: "Tommy sent a different time for Grace Hopper. The time already saved was kept." })
    expect((await repo.records.get(other.id))?.elapsedMs).toBe(300_000)
  })

  it("refuses a log that does not replay, an unknown meeting or a removed item, and writes nothing", async () => {
    const { meeting, item } = await setup()
    const bad = await repo.records.importDeviceResult(resultFor(meeting.id, item.id, [{ type: "stop", at: t0 }], 1), "tommy-01", t0)
    expect(bad).toMatchObject({ kind: "rejected", reason: expect.stringContaining("The time for Ada Lovelace from Tommy was not saved") })
    expect(await repo.records.importDeviceResult(resultFor("nope", item.id, log(1000), 2), "tommy-01", t0)).toMatchObject({ kind: "rejected" })
    expect(await repo.records.importDeviceResult(resultFor(meeting.id, "gone", log(1000), 3), "tommy-01", t0)).toMatchObject({ kind: "rejected" })
    expect(await repo.records.get(item.id)).toBeUndefined()
  })
})
