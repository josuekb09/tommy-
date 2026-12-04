import type { AgendaItem, ClubRules, Meeting, ProfileDefinition } from "../domain"
import { insertItem, moveItem, participantTiming } from "../engine/agenda"
import type { AgendaEvent } from "./protocol"

/**
 * Applies a change made on Tommy (skip, move, Table Topics guest) to the
 * meeting. Pure and idempotent: Tommy resends a change until agenda_ack, so
 * applying it twice gives the same meeting. Returns undefined when the change
 * cannot apply (unknown item), so it is not acknowledged.
 */
export function applyAgendaEvent(
  meeting: Meeting,
  event: AgendaEvent,
  options: { rules: ClubRules; clubProfiles?: Record<string, ProfileDefinition>; newId: () => string },
): Meeting | undefined {
  const all = meeting.segments.flatMap(segment => segment.items)
  const item = all.find(candidate => candidate.id === event.itemId)

  if (event.op === "guest") {
    if (item) return meeting // already added
    const { timing, profileId } = participantTiming(meeting, options.rules, options.clubProfiles)
    const guest: AgendaItem = {
      id: event.itemId,
      order: 0,
      role: "TableTopicsSpeaker",
      personName: (event.name ?? "Guest").trim() || "Guest",
      guest: true,
      timing,
      ...(profileId && { profileId }),
    }
    let next = meeting
    if (!next.segments.some(segment => segment.kind === "table_topics"))
      next = { ...next, segments: [...next.segments, { id: options.newId(), kind: "table_topics", items: [] }] }
    return insertItem(next, next.segments.find(segment => segment.kind === "table_topics")!.id, guest)
  }

  if (!item) return undefined
  if (event.op === "skip") {
    return item.skipped ? meeting : mapItem(meeting, item.id, current => ({ ...current, skipped: true }))
  }

  // move: right after `after` when it is in the same segment, first when after is null, else last in the segment.
  const segment = meeting.segments.find(candidate => candidate.items.some(entry => entry.id === item.id))!
  const others = [...segment.items].sort((a, b) => a.order - b.order).filter(entry => entry.id !== item.id)
  const afterIndex = event.after === null ? -1 : others.findIndex(entry => entry.id === event.after)
  const to = event.after === null ? 0 : afterIndex < 0 ? others.length : afterIndex + 1
  return moveItem(meeting, item.id, to)
}

function mapItem(meeting: Meeting, itemId: string, change: (item: AgendaItem) => AgendaItem): Meeting {
  return {
    ...meeting,
    segments: meeting.segments.map(segment => ({ ...segment, items: segment.items.map(item => (item.id === itemId ? change(item) : item)) })),
  }
}
