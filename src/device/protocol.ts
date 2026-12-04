import { z } from "zod"
import {
  agendaRoles,
  isTimed,
  type ClubRules,
  type Meeting,
  type ProfileDefinition,
  type SegmentKind,
  type TimedRecord,
  type TimingAction,
  type TimingProfile,
} from "../domain"
import { orderedItems, participantTiming } from "../engine/agenda"
import { activityLabel, definitionOf, rangeLabel, resolveProfile } from "../engine/profiles"
import { applyAction, buildRecord, replay } from "../engine/timing"
import { signalSchema, timingActionSchema } from "../storage/schema"

/**
 * The device link protocol, version 1: what the site sends to the Tommy device
 * and what the device sends back. Pure: no network, no storage, no clock.
 * Normative description: docs/DEVICE_PROTOCOL.md.
 */

export const PROTOCOL_VERSION = 1
/** The firmware keeps the programme in a 16 KiB buffer; a bigger programme is refused before sending. */
export const MAX_PROGRAMME_BYTES = 16 * 1024

const segmentKinds = ["opening", "prepared_speeches", "table_topics", "evaluations", "reports", "other"] as const satisfies readonly SegmentKind[]
const seconds = z
  .number()
  .int()
  .min(0)
  .max(24 * 3600)

/** A TimingProfile with short keys and only the non-default options, so the firmware parses less. */
export const shortProfileSchema = z.object({
  green: seconds,
  amber: seconds,
  red: seconds,
  grace: seconds,
  dq: z.boolean(),
  graceUnder: seconds.optional(),
  redOnly: z.literal(true).optional(),
  redAt: z.enum(["reach", "exceed"]).optional(),
  overtime: z.enum(["afterGrace", "never"]).optional(),
})
export type ShortProfile = z.infer<typeof shortProfileSchema>

export const programmeItemSchema = z.object({
  id: z.string().min(1).max(64),
  seg: z.enum(segmentKinds),
  role: z.enum(agendaRoles),
  /** Shown on the Timer's screen only; never on the front screen in contest mode. */
  person: z.string().max(80).optional(),
  /** What is timed, without names: "Speech", "Evaluation", "Table Topics". */
  label: z.string().max(60),
  /** "5:00 to 7:00" or "up to 2:00". */
  range: z.string().max(40),
  p: shortProfileSchema,
})
export type ProgrammeItem = z.infer<typeof programmeItemSchema>

export const programmeSchema = z.object({
  v: z.literal(PROTOCOL_VERSION),
  type: z.literal("meeting"),
  meetingId: z.string().min(1).max(64),
  /** Grows with every send of the same meeting; the device ignores a rev it already has or an older one. */
  rev: z.number().int().min(1),
  sentAt: z.number().int(),
  tok: z.string().min(12).max(39),
  title: z.string().max(80),
  contest: z.boolean(),
  items: z.array(programmeItemSchema).max(80),
  /** Timing for Table Topics speakers added on the device during the meeting. */
  tableTopics: z.object({ p: shortProfileSchema }).optional(),
})
export type Programme = z.infer<typeof programmeSchema>

/**
 * A change made on Tommy during the meeting (DEVICE_PROTOCOL.md, "Agenda changes"):
 * skip a speaker, move one, or add a Table Topics guest. Resent until agenda_ack.
 */
function agendaEventSchema() {
  return z.object({
    ev: z.literal("agenda"),
    meetingId: z.string().min(1).max(64),
    seq: z.number().int().min(0),
    op: z.enum(["skip", "move", "guest"]),
    itemId: z.string().min(1).max(64),
    /** move: the item it now follows; null puts it first in its segment. */
    after: z.string().max(64).nullable().optional(),
    /** guest: the name shown on Tommy ("Guest 2"). */
    name: z.string().max(80).optional(),
  })
}
export type AgendaEvent = z.infer<ReturnType<typeof agendaEventSchema>>

export const deviceEventSchema = z.discriminatedUnion("ev", [
  z.object({ ev: z.literal("meeting_loaded"), meetingId: z.string(), rev: z.number().int() }),
  z.object({ ev: z.literal("error"), code: z.string(), message: z.string().optional(), meetingId: z.string().optional(), rev: z.number().int().optional() }),
  z.object({ ev: z.literal("paired"), token: z.string() }),
  z.object({ ev: z.literal("pairFailed"), token: z.string() }),
  z.object({ ev: z.literal("pong") }),
  agendaEventSchema(),
])
export type DeviceEvent = z.infer<typeof deviceEventSchema>

export const resultSchema = z.object({
  v: z.literal(PROTOCOL_VERSION),
  type: z.literal("result"),
  meetingId: z.string().min(1).max(64),
  itemId: z.string().min(1).max(64),
  actions: z.array(timingActionSchema).min(1).max(500),
  elapsedMs: z.number().int().min(0),
  signalReached: signalSchema,
  /** Counts up on the device for each result it sends; the site keeps one copy of each itemId + seq. */
  seq: z.number().int().min(0),
  /**
   * "epoch": every `at` is Unix time in ms (the device had SNTP time). "device": `at` counts from an
   * arbitrary device origin (no SNTP yet); the site shifts the log so it ends when the result arrived.
   * Durations are exact either way. Default "epoch".
   */
  clock: z.enum(["epoch", "device"]).optional(),
})
export type DeviceResult = z.infer<typeof resultSchema>

export const toShortProfile = (p: TimingProfile): ShortProfile => ({
  green: p.green,
  amber: p.amber,
  red: p.red,
  grace: p.graceSeconds,
  dq: p.disqualifyEnabled,
  ...(p.graceUnderSeconds !== undefined && { graceUnder: p.graceUnderSeconds }),
  ...(p.redOnly && { redOnly: true as const }),
  ...(p.redAt === "exceed" && { redAt: "exceed" as const }),
  ...(p.overtime === "never" && { overtime: "never" as const }),
})

export const fromShortProfile = (p: ShortProfile): TimingProfile => ({
  green: p.green,
  amber: p.amber,
  red: p.red,
  graceSeconds: p.grace,
  disqualifyEnabled: p.dq,
  ...(p.graceUnder !== undefined && { graceUnderSeconds: p.graceUnder }),
  ...(p.redOnly && { redOnly: true }),
  ...(p.redAt && { redAt: p.redAt }),
  ...(p.overtime && { overtime: p.overtime }),
})

export type ProgrammeOptions = {
  /** The paired device's token. */
  token: string
  sentAt: number
  /** The club's edited and custom profiles, as resolveProfile needs them. */
  clubProfiles?: Record<string, ProfileDefinition>
  /** Shown on the device's welcome screen: usually the club name. Defaults to the theme, then "Meeting". */
  title?: string
}

/**
 * The programme for the device: every timed item in agenda order, with its
 * thresholds resolved from the club rules exactly as repo.meetings.applyClubRules
 * does, so the device and the site time with the same profile.
 */
export function programmeFromMeeting(meeting: Meeting, rules: ClubRules, rev: number, options: ProgrammeOptions): Programme {
  const { clubProfiles = {} } = options
  const segmentOf = new Map(meeting.segments.flatMap(segment => segment.items.map(item => [item.id, segment.kind] as const)))
  const items = orderedItems(meeting)
    .filter(isTimed)
    .map((item): ProgrammeItem => {
      const profile = resolveProfile(definitionOf(item.timing, item.profileId, clubProfiles), rules, item.role === "TableTopicsSpeaker")
      const person = item.personName.trim()
      return {
        id: item.id,
        seg: segmentOf.get(item.id)!,
        role: item.role,
        ...(person && { person: person.slice(0, 80) }),
        label: activityLabel(item.role),
        range: rangeLabel(profile),
        p: toShortProfile(profile),
      }
    })
  const hasTableTopics = meeting.segments.some(segment => segment.kind === "table_topics")
  const tt = participantTiming(meeting, rules, clubProfiles).timing
  return {
    v: PROTOCOL_VERSION,
    type: "meeting",
    meetingId: meeting.id,
    rev,
    sentAt: options.sentAt,
    tok: options.token,
    title: (options.title ?? meeting.theme ?? "Meeting").slice(0, 80),
    contest: rules.contestMode,
    items,
    ...(hasTableTopics && { tableTopics: { p: toShortProfile(resolveProfile(definitionOf(tt, undefined, clubProfiles), rules, true)) } }),
  }
}

/** The JSON to publish, or why it cannot be sent. */
export function encodeProgramme(programme: Programme): { ok: true; json: string; bytes: number } | { ok: false; reason: string } {
  const checked = programmeSchema.safeParse(programme)
  if (!checked.success) return { ok: false, reason: `The programme is not valid: ${checked.error.issues[0]?.message ?? "unknown problem"}.` }
  const json = JSON.stringify(checked.data)
  const bytes = new TextEncoder().encode(json).length
  if (bytes > MAX_PROGRAMME_BYTES)
    return {
      ok: false,
      reason: `The programme is too big for Tommy (${Math.ceil(bytes / 1024)} KB, the limit is ${MAX_PROGRAMME_BYTES / 1024} KB). Remove some agenda items.`,
    }
  return { ok: true, json, bytes }
}

export type RecordFromResult = { ok: true; record: TimedRecord; agrees: boolean } | { ok: false; reason: string }

/**
 * Turns a device result into the record the site stores. The action log is
 * the source of truth: it must replay without a single invalid action and end
 * stopped; elapsed time and the signal are derived again here with the site's
 * profile. `agrees` is false when the device's own totals differ, which the
 * link logs without overriding the log.
 */
export function recordFromResult(result: DeviceResult, profile: TimingProfile, options: { receivedAt: number }): RecordFromResult {
  let actions: TimingAction[] = result.actions
  if (result.clock === "device") {
    const shift = options.receivedAt - actions[actions.length - 1].at
    actions = actions.map(action => ({ ...action, at: action.at + shift }))
  }
  let state = replay([])
  for (const [index, action] of actions.entries()) {
    if (index > 0 && action.at < actions[index - 1].at) return { ok: false, reason: `Action ${index + 1} (${action.type}) goes back in time.` }
    const next = applyAction(state, action)
    if (!next) return { ok: false, reason: `Action ${index + 1} (${action.type}) is not valid at that point, so the time cannot be trusted.` }
    state = next
  }
  if (state.state.status !== "stopped") return { ok: false, reason: "The speech was not stopped on the device." }
  const record = buildRecord(result.itemId, result.meetingId, actions, profile)
  return { ok: true, record, agrees: record.elapsedMs === result.elapsedMs && record.signalReached === result.signalReached }
}

/** What the site did with a device result. Only saved and duplicate results are acknowledged with result_ack. */
export type ImportOutcome =
  { kind: "saved"; record: TimedRecord; agrees: boolean } | { kind: "duplicate" } | { kind: "conflict"; reason: string } | { kind: "rejected"; reason: string }

export const shouldAcknowledge = (outcome: ImportOutcome) => outcome.kind === "saved" || outcome.kind === "duplicate"

/**
 * True when `longer` is `shorter` with more actions after it. Compared by
 * action types, values and the gaps between them, so a log whose device
 * clock was shifted differently on arrival still matches.
 */
export function extendsLog(shorter: TimingAction[], longer: TimingAction[]): boolean {
  if (shorter.length > longer.length || !shorter.length) return shorter.length === 0
  const shape = (log: TimingAction[], index: number) => ({ ...log[index], at: log[index].at - log[0].at })
  return shorter.every((_, index) => JSON.stringify(shape(shorter, index)) === JSON.stringify(shape(longer, index)))
}
