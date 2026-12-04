import { announceSchema, command, eventSchema, newToken, pairCode, pairTopic, parseJson, topicsFor, type PairedDevice } from "../cloud/devices"
import type { Router } from "./transport"

export type PairOutcome = { ok: true; device: PairedDevice } | { ok: false; reason: string }

/** Resolves with the first value `start` reports, or undefined after `ms`. `start` returns its own clean-up. */
export function waitFor<T>(start: (done: (value: T) => void) => () => void, ms: number): Promise<T | undefined> {
  return new Promise(resolve => {
    let finished = false
    let stop: () => void = () => {}
    const finish = (value: T | undefined) => {
      if (finished) return
      finished = true
      clearTimeout(timer)
      stop()
      resolve(value)
    }
    const timer = setTimeout(() => finish(undefined), ms)
    stop = start(value => finish(value))
    if (finished) stop()
  })
}

/**
 * Pairs this browser with the device showing `input` (docs/DEVICE_PROTOCOL.md, Pairing):
 * 1. read the device's retained announcement on tommy/pair/<code>;
 * 2. send a new token with the code on tommy/<id>/cmd;
 * 3. wait for "paired" (or "pairFailed") with that token on tommy/<id>/event.
 */
export async function pairWithDevice(
  router: Router,
  input: string,
  options: {
    browserName: string
    now: () => number
    /** From a QR link: the device the code must belong to. */
    expectedId?: string
    announceMs?: number
    answerMs?: number
    settleMs?: number
  },
): Promise<PairOutcome> {
  const code = pairCode(input)
  if (!code) return { ok: false, reason: "The code has 6 digits. You find it on Tommy's screen." }
  if (router.status !== "connected") return { ok: false, reason: "Not connected to the broker yet. Check the connection above." }
  const announce = await waitFor<ReturnType<typeof announceSchema.parse>>(
    done =>
      router.listen(pairTopic(code), (_, payload) => {
        const parsed = parseJson(announceSchema, payload)
        if (parsed) done(parsed)
      }),
    options.announceMs ?? 8_000,
  )
  if (!announce) return { ok: false, reason: "No Tommy is showing this code. Check the code on Tommy's screen." }
  if (options.expectedId && announce.id !== options.expectedId)
    return { ok: false, reason: "This code belongs to another Tommy. Scan the QR code again, or type the code on Tommy's screen." }
  const token = newToken()
  const topics = topicsFor(announce.id)
  const answer = await waitFor<string>(done => {
    const off = router.listen(topics.event, (_, payload) => {
      const event = parseJson(eventSchema, payload)
      if (event?.token === token && (event.ev === "paired" || event.ev === "pairFailed")) done(event.ev)
    })
    // A real broker needs a moment to confirm the subscription before the device answers.
    const send = setTimeout(() => router.publish(topics.cmd, command(token, "pair", { code, token, name: options.browserName })), options.settleMs ?? 300)
    return () => {
      clearTimeout(send)
      off()
    }
  }, options.answerMs ?? 10_000)
  if (answer !== "paired")
    return {
      ok: false,
      reason: answer ? "Tommy did not accept this code. Show a new code on Tommy and try again." : "Tommy did not answer. Check that it is on and connected.",
    }
  return {
    ok: true,
    device: {
      id: announce.id,
      name: (announce.name ?? `Tommy ${announce.id}`).slice(0, 60),
      token,
      ...(announce.place && { place: announce.place.slice(0, 60) }),
      pairedAt: options.now(),
    },
  }
}
