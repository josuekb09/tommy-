import type { Signal, TimeResult, TimingProfile, WithinRule } from "../../domain"

/**
 * Signal shown while timing. Thresholds are inclusive at the start: green
 * appears at exactly 5:00.000, not at 4:59.999. Red appears on reaching the
 * red time, or 1 ms after it when the profile says `redAt: "exceed"`.
 * Overtime begins once the grace period after red has passed (strictly later
 * than red + grace), which matches the contest qualification boundary.
 * See docs/TIMING_SPEC.md §3.
 */
export function signalAt(elapsedMs: number, profile: TimingProfile): Signal {
  const s = (seconds: number) => seconds * 1000
  const exceed = profile.redAt === "exceed"
  const pastLimit = elapsedMs > s(profile.red + profile.graceSeconds)
  if (pastLimit && profile.disqualifyEnabled) return "disqualified"
  // With red-on-exceed and no grace, red itself is the last signal; overtime would hide it.
  const overtimeShown = profile.overtime !== "never" && !(exceed && profile.graceSeconds === 0)
  if (pastLimit && overtimeShown) return "overtime"
  if (exceed ? elapsedMs > s(profile.red) : elapsedMs >= s(profile.red)) return "red"
  if (profile.redOnly) return "none"
  if (elapsedMs >= s(profile.amber)) return "amber"
  if (elapsedMs >= s(profile.green)) return "green"
  return "none"
}

/**
 * Result for reports. "strict" is green to red; "grace" widens the window by
 * the grace periods (graceUnderSeconds below green, graceSeconds above red).
 * Contest profiles always use their grace window. Red-only profiles have no
 * minimum. Both window edges count as within time.
 */
export function resultFor(elapsedMs: number, profile: TimingProfile, rule: WithinRule): TimeResult {
  const { minMs, maxMs } = qualifyingWindow(profile, rule)
  const outcome: TimeResult = elapsedMs < minMs ? "under" : elapsedMs > maxMs ? "over" : "within"
  return outcome !== "within" && profile.disqualifyEnabled ? "disqualified" : outcome
}

/** The window `resultFor` counts as within time, and the grace that widened it (seconds). */
export function qualifyingWindow(profile: TimingProfile, rule: WithinRule) {
  const useGrace = rule === "grace" || profile.disqualifyEnabled
  const graceOverSeconds = useGrace ? profile.graceSeconds : 0
  const graceUnderSeconds = useGrace && !profile.redOnly ? (profile.graceUnderSeconds ?? profile.graceSeconds) : 0
  return {
    minMs: profile.redOnly ? 0 : Math.max(0, profile.green - graceUnderSeconds) * 1000,
    maxMs: (profile.red + graceOverSeconds) * 1000,
    graceOverSeconds,
    graceUnderSeconds,
  }
}

const order: Signal[] = ["none", "green", "amber", "red", "overtime", "disqualified"]
export const signalRank = (signal: Signal) => order.indexOf(signal)

/**
 * The next signal a running speech will reach, and in how long: "amber in 0:20"
 * on the Timer's screen only (never the speaker's). Undefined after the last one.
 */
export function nextSignal(elapsedMs: number, profile: TimingProfile): { signal: Signal; inMs: number } | undefined {
  const current = signalAt(elapsedMs, profile)
  const s = (seconds: number) => seconds * 1000
  const limit = s(profile.red + profile.graceSeconds) + 1
  const red = profile.redAt === "exceed" ? s(profile.red) + 1 : s(profile.red)
  const candidates = profile.redOnly ? [red, limit] : [s(profile.green), s(profile.amber), red, limit]
  for (const at of candidates) {
    if (at <= elapsedMs) continue
    const signal = signalAt(at, profile)
    if (signalRank(signal) > signalRank(current)) return { signal, inMs: at - elapsedMs }
  }
  return undefined
}
