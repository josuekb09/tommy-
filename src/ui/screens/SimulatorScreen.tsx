import { useEffect, useState, useSyncExternalStore } from "react"
import { ArrowDown, Check, Plus, Square, Play, SkipForward, Undo2, UserPlus } from "lucide-react"
import { createRouter } from "../../device/transport"
import { FakeDevice, REHEARSAL_ID, rehearsalPresets, type ConnectionLight, type RehearsalPreset } from "../../device/simulator"
import { QrCode } from "../qr"
import { formatClock, roleLabels } from "../../engine/profiles"
import { createWallClock } from "../../engine/timing"
import { connectionText, createTransport } from "../device"
import { SignalIcon, signalPresentation } from "../signals"
import type { MqttStatus } from "../../cloud/mqtt"

const lightWords: Record<ConnectionLight, string> = {
  off: "off",
  waiting: "blue, breathing (waiting for the programme)",
  received: "one white turn (programme received)",
}

/** "AMBER" → "Amber", as on the rear screen. */
const sentence = (word: string) => word.charAt(0) + word.slice(1).toLowerCase()

const ID_KEY = "tommy.sim.id"
function simulatorId() {
  let id = localStorage.getItem(ID_KEY)
  if (!id) {
    id = `sim-${Math.random().toString(36).slice(2, 8)}`
    localStorage.setItem(ID_KEY, id)
  }
  return id
}

/**
 * A Tommy device in the browser (#/simulator). It speaks exactly the protocol
 * of docs/DEVICE_PROTOCOL.md over the same connection as the site, times with
 * the site's engine, and shows the Timer's rear screen and the front screen.
 */
export function SimulatorScreen() {
  // One simulated device for the life of the page.
  const [setup] = useState(() => {
    const transport = createTransport()
    if (!transport) return undefined
    const router = createRouter(transport)
    const device = new FakeDevice({ router, id: simulatorId(), now: createWallClock(), store: localStorage, name: "Tommy simulator", site: location.origin })
    return { router, device }
  })
  const [status, setStatus] = useState<{ status: MqttStatus; error: string }>({ status: "idle", error: "" })
  const [, setTick] = useState(0)
  const [results, setResults] = useState<string[]>([])
  const [showResults, setShowResults] = useState(false)

  useEffect(() => {
    if (!setup) return
    const offStatus = setup.router.onStatus((s, error) => setStatus({ status: s, error }))
    setup.router.transport.connect()
    setup.device.start()
    const leave = () => setup.device.stop()
    window.addEventListener("pagehide", leave)
    return () => {
      window.removeEventListener("pagehide", leave)
      offStatus()
      setup.device.stop()
      setup.router.transport.close()
    }
  }, [setup])

  const version = useSyncExternalStore(
    listener => setup?.device.subscribe(listener) ?? (() => {}),
    () => setup?.device.version ?? 0,
  )
  void version
  const busy = setup?.device.busyItem()
  // The clock, the connection light and the LED test move with time: redraw 4 times a second.
  useEffect(() => {
    const id = setInterval(() => setTick(tick => tick + 1), 250)
    return () => clearInterval(id)
  }, [])
  useEffect(() => {
    if (!setup || !showResults) return
    let live = true
    void setup.device.resultsLinks().then(links => live && setResults(links))
    return () => {
      live = false
    }
  }, [setup, showResults, version])

  if (!setup)
    return (
      <main className="sim-root">
        <h1>Tommy simulator</h1>
        <p role="alert">Set up the connection on the Device page first (Settings › Tommy device).</p>
      </main>
    )

  const { device } = setup
  const programme = device.programme
  const items = device.items()
  const selected = items.find(item => item.id === device.selectedId)
  const signal = selected?.signal ?? "none"
  const { label: word } = signalPresentation[signal]
  const running = selected?.status === "running"
  const blocked = !!busy && busy.id !== selected?.id
  const online = status.status === "connected"
  const light = device.connectionLight(online)
  const check = device.readyCheck(online)
  const pairUrl = device.pairLink()
  const welcome = device.welcome()
  const timedCount = items.filter(item => item.status === "stopped" && item.id !== REHEARSAL_ID).length
  // The LED ring shows the test colour while the check runs.
  const ring = check?.led ?? signal
  const front = (
    <section className={`ts-stage sim-front signal-${ring}`} aria-label={`Front screen: ${signalPresentation[ring].label.toLowerCase()}`}>
      <SignalIcon signal={ring} size={64} />
      <span className="sim-front-word">{signalPresentation[ring].label}</span>
      {/* The front screen never shows a name in contest mode (docs/SIGNAL_OUTPUT.md, rule 3). */}
      {selected && <small>{programme?.contest ? selected.label : (selected.person ?? selected.label)}</small>}
    </section>
  )

  return (
    <main className="sim-root">
      <header className="sim-header">
        <h1>Tommy simulator</h1>
        <p>
          <span role="status">{connectionText(status.status, status.error)}</span> · {device.id}
          {programme && ` · ${programme.title} · rev ${programme.rev}`}
          {device.pending && ` · rev ${device.pending.rev} waits for Stop`}
          {device.queue.length > 0 && ` · ${device.queue.length} ${device.queue.length === 1 ? "result" : "results"} waiting for the site`}
          {device.outbox.length > 0 && ` · ${device.outbox.length} agenda ${device.outbox.length === 1 ? "change" : "changes"} waiting for the site`}
        </p>
        <p className={`sim-light light-${light}`} data-light={light}>
          LED ring: {lightWords[light]}
        </p>
      </header>

      {device.code && (
        <section className="sim-pair" aria-label="Pairing code">
          <span>Pairing code</span>
          <b>{`${device.code.slice(0, 3)} ${device.code.slice(3)}`}</b>
          {pairUrl && <QrCode text={pairUrl} label="Pairing QR code" size={180} />}
          <small>Scan the QR code with the phone, or type the code on the site: Settings › Tommy device › Pair.</small>
        </section>
      )}

      {welcome && !busy && (
        <p className="sim-welcome" aria-label="Welcome screen">
          {welcome}
        </p>
      )}

      <section className="sim-tools" aria-label="Before the meeting">
        <button className="secondary-button" onClick={() => device.startReadyCheck()} disabled={!!busy}>
          Ready for tonight
        </button>
        {programme && (
          <button className="secondary-button" onClick={() => setShowResults(show => !show)} aria-expanded={showResults} disabled={!timedCount}>
            Results by QR code
          </button>
        )}
      </section>
      {check && (
        <section className="sim-check" aria-label="Ready for tonight">
          <ul>
            {check.lines.map(line => (
              <li key={line}>{line}</li>
            ))}
            <li>{check.led ? `LED test: ${sentence(signalPresentation[check.led].label)}` : "LED test: done"}</li>
          </ul>
        </section>
      )}
      {showResults && programme && (
        <section className="sim-results" aria-label="Results QR codes">
          {results.length === 0 && <p>No speech timed yet.</p>}
          {results.map((link, i) => (
            <figure key={link}>
              <QrCode text={link} label={`Results QR code ${i + 1} of ${results.length}`} />
              <figcaption>{results.length > 1 ? `${i + 1} of ${results.length} · ` : ""}Scan with the phone to import the times.</figcaption>
            </figure>
          ))}
        </section>
      )}
      {!device.code && (
        <button className="secondary-button sim-new-code" onClick={() => device.newPairCode()}>
          <Plus size={18} aria-hidden="true" />
          Pair another browser
        </button>
      )}

      {!programme && (
        <section className="sim-rehearsal" aria-label="Rehearsal">
          <p className="sim-empty">Waiting for the programme. On the site: Meeting › Send to Tommy. Or rehearse:</p>
          <div className="sim-buttons">
            {(Object.keys(rehearsalPresets) as RehearsalPreset[]).map(preset => (
              <button
                key={preset}
                className="secondary-button"
                aria-pressed={device.rehearsal === preset}
                onClick={() => device.startRehearsal(preset)}
                disabled={!!busy}
              >
                {rehearsalPresets[preset].label}
              </button>
            ))}
          </div>
        </section>
      )}

      {items.length > 0 && (
        <div className="sim-layout">
          <section className="sim-queue" aria-label="Queue">
            <ul>
              {items.map(item => (
                <li key={item.id} className={item.skipped ? "sim-skipped" : undefined}>
                  <button aria-pressed={item.id === selected?.id} onClick={() => device.select(item.id)}>
                    <span>
                      <b>{item.person ?? roleLabels[item.role]}</b>
                      <small>
                        {roleLabels[item.role]} · {item.range}
                        {item.skipped && " · Skipped"}
                      </small>
                    </span>
                    {item.status !== "idle" && (
                      <span className="sim-done">
                        {formatClock(item.elapsedMs)}
                        {item.status === "stopped" && <Check size={16} aria-label="done" />}
                      </span>
                    )}
                  </button>
                </li>
              ))}
            </ul>
            {programme && selected && (
              <div className="sim-buttons sim-agenda">
                <button
                  className="secondary-button"
                  onClick={() => device.skip(selected.id)}
                  disabled={selected.skipped || selected.status !== "idle"}
                  aria-label={`Skip ${selected.person ?? selected.label}`}
                >
                  <SkipForward size={18} aria-hidden="true" />
                  Skip
                </button>
                <button className="secondary-button" onClick={() => device.moveLater(selected.id)} disabled={items.at(-1)?.id === selected.id}>
                  <ArrowDown size={18} aria-hidden="true" />
                  Move later
                </button>
                {programme.tableTopics && (
                  <button className="secondary-button" onClick={() => device.addGuest()} disabled={!!busy}>
                    <UserPlus size={18} aria-hidden="true" />+ Guest
                  </button>
                )}
              </div>
            )}
          </section>

          {selected && (
            <section className="sim-timer" aria-label="Timer screen">
              <p className="sim-who">
                <b>{selected.person ?? roleLabels[selected.role]}</b> · {selected.label} · {selected.range}
              </p>
              <p className="sim-clock" aria-label="Elapsed time">
                {formatClock(selected.elapsedMs)}
              </p>
              <ThresholdBar
                elapsedMs={selected.elapsedMs}
                green={selected.p.green}
                amber={selected.p.amber}
                red={selected.p.red}
                redOnly={!!selected.p.redOnly}
              />
              <p className="sim-word">
                <SignalIcon signal={signal} size={22} /> {word}
              </p>
              {/* Timer's screen only: the front screen never shows what comes next. */}
              {selected.next && (
                <p className="sim-hint" aria-label="Next signal">
                  {sentence(signalPresentation[selected.next.signal].label)} in {formatClock(selected.next.inMs)}
                </p>
              )}
              {blocked && <p role="alert">{busy?.person ?? "Another speaker"} is still being timed. Stop that first.</p>}
              <div className="sim-buttons">
                <button className="secondary-button" onClick={() => device.press("offset")} disabled={selected.status === "idle" || blocked}>
                  +10 s
                </button>
                <button className="primary-button" onClick={() => device.press(running ? "stop" : "start")} disabled={blocked || selected.status === "stopped"}>
                  {running ? <Square size={18} aria-hidden="true" /> : <Play size={18} aria-hidden="true" />}
                  {running ? "Stop" : selected.status === "paused" ? "Resume" : "Start"}
                </button>
                <button className="secondary-button" onClick={() => device.press("undo")} disabled={selected.status === "idle" || blocked}>
                  <Undo2 size={18} aria-hidden="true" />
                  Undo
                </button>
              </div>
            </section>
          )}

          {front}
        </div>
      )}
      {/* No programme: the LED test still shows on the ring. */}
      {items.length === 0 && check?.led && front}
    </main>
  )
}

/** The progress bar with the green, amber and red marks, as on the device's rear screen. */
function ThresholdBar({ elapsedMs, green, amber, red, redOnly }: { elapsedMs: number; green: number; amber: number; red: number; redOnly: boolean }) {
  const end = red * 1.15
  const at = (seconds: number) => `${Math.min(100, (seconds / end) * 100)}%`
  return (
    <div
      className="sim-bar"
      role="img"
      aria-label={
        redOnly ? `Red at ${formatClock(red * 1000)}` : `Green ${formatClock(green * 1000)}, amber ${formatClock(amber * 1000)}, red ${formatClock(red * 1000)}`
      }
    >
      <div className="sim-bar-fill" style={{ width: at(elapsedMs / 1000) }} />
      {!redOnly && <i className="sim-mark green" style={{ left: at(green) }} />}
      {!redOnly && <i className="sim-mark amber" style={{ left: at(amber) }} />}
      <i className="sim-mark red" style={{ left: at(red) }} />
    </div>
  )
}
