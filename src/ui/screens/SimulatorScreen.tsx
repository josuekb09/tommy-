import { useEffect, useState, useSyncExternalStore } from "react"
import { Check, Plus, Square, Play, Undo2 } from "lucide-react"
import { createRouter } from "../../device/transport"
import { FakeDevice } from "../../device/simulator"
import { formatClock, roleLabels } from "../../engine/profiles"
import { createWallClock } from "../../engine/timing"
import { connectionText, createTransport } from "../device"
import { SignalIcon, signalPresentation } from "../signals"
import type { MqttStatus } from "../../cloud/mqtt"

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
    const device = new FakeDevice({ router, id: simulatorId(), now: createWallClock(), store: localStorage, name: "Tommy simulator" })
    return { router, device }
  })
  const [status, setStatus] = useState<{ status: MqttStatus; error: string }>({ status: "idle", error: "" })
  const [, setTick] = useState(0)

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
  useEffect(() => {
    if (busy?.status !== "running") return
    const id = setInterval(() => setTick(tick => tick + 1), 250)
    return () => clearInterval(id)
  }, [busy?.status])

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

  return (
    <main className="sim-root">
      <header className="sim-header">
        <h1>Tommy simulator</h1>
        <p>
          <span role="status">{connectionText(status.status, status.error)}</span> · {device.id}
          {programme && ` · ${programme.title} · rev ${programme.rev}`}
          {device.pending && ` · rev ${device.pending.rev} waits for Stop`}
          {device.queue.length > 0 && ` · ${device.queue.length} ${device.queue.length === 1 ? "result" : "results"} waiting for the site`}
        </p>
      </header>

      {device.code && (
        <section className="sim-pair" aria-label="Pairing code">
          <span>Pairing code</span>
          <b>{`${device.code.slice(0, 3)} ${device.code.slice(3)}`}</b>
          <small>Type it on the site: Settings › Tommy device › Pair.</small>
        </section>
      )}
      {!device.code && (
        <button className="secondary-button sim-new-code" onClick={() => device.newPairCode()}>
          <Plus size={18} aria-hidden="true" />
          Pair another browser
        </button>
      )}

      {!programme ? (
        <p className="sim-empty">Waiting for the programme. On the site: Meeting › Send to Tommy.</p>
      ) : (
        <div className="sim-layout">
          <section className="sim-queue" aria-label="Queue">
            <ul>
              {items.map(item => (
                <li key={item.id}>
                  <button aria-pressed={item.id === selected?.id} onClick={() => device.select(item.id)}>
                    <span>
                      <b>{item.person ?? roleLabels[item.role]}</b>
                      <small>
                        {roleLabels[item.role]} · {item.range}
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

          <section className={`ts-stage sim-front signal-${signal}`} aria-label={`Front screen: ${word.toLowerCase()}`}>
            <SignalIcon signal={signal} size={64} />
            <span className="sim-front-word">{word}</span>
            {/* The front screen never shows a name in contest mode (docs/SIGNAL_OUTPUT.md, rule 3). */}
            {selected && <small>{programme.contest ? selected.label : (selected.person ?? selected.label)}</small>}
          </section>
        </div>
      )}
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
