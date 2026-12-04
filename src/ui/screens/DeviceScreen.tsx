import { useEffect, useRef, useState, type FormEvent } from "react"
import { Cpu, Link2, MonitorSmartphone, Trash2 } from "lucide-react"
import { browserName, cleanHost, isSupportedBroker, isValidHost, loadBroker, saveBroker } from "../../cloud/devices"
import { pairWithDevice } from "../../device/pairing"
import { connectionText, useDevice, type TransportChoice } from "../device"
import type { Notify } from "../hooks"
import { clock } from "../runtime"

const deviceStatusText = { online: "Online", offline: "Offline", unknown: "Status unknown" } as const

/** Connect to the broker, pair a Tommy, see its state. The broker login stays in this browser. */
export function DeviceScreen({
  readOnly,
  notify,
  pairLink,
  paired,
}: {
  readOnly: boolean
  notify: Notify
  /** Opened from the QR code on Tommy (#/pair?code=…&id=…): pairs by itself once connected. */
  pairLink?: { code: string; id: string }
  paired?: () => void
}) {
  const device = useDevice()
  const saved = loadBroker()
  const [choice, setChoice] = useState<TransportChoice>(device.choice)
  const [host, setHost] = useState(saved?.host ?? "")
  const [username, setUsername] = useState(saved?.username ?? "")
  const [password, setPassword] = useState(saved?.password ?? "")
  const [problem, setProblem] = useState("")
  const [code, setCode] = useState(pairLink?.code ?? "")
  const [pairing, setPairing] = useState(false)
  const [pairProblem, setPairProblem] = useState("")

  const connect = (event: FormEvent) => {
    event.preventDefault()
    setProblem("")
    if (choice === "broker") {
      const clean = cleanHost(host)
      if (!isValidHost(clean)) return setProblem("Type the broker address, for example abc123.eu-central-1.emqxsl.com.")
      if (!isSupportedBroker(clean))
        return setProblem("Tommy works with an EMQX Cloud (…emqxsl.com) or HiveMQ Cloud (…hivemq.cloud) broker. Copy the address from the broker's console.")
      saveBroker({ host: clean, username: username.trim(), password })
      setHost(clean)
    }
    device.reconnect(choice)
  }

  const runPairing = async (typed: string, expectedId?: string) => {
    if (!device.router) return setPairProblem("Connect first.")
    setPairing(true)
    setPairProblem("")
    const outcome = await pairWithDevice(device.router, typed, { browserName: browserName(navigator.userAgent), now: clock, expectedId })
    setPairing(false)
    if (!outcome.ok) return setPairProblem(outcome.reason)
    device.addDevice(outcome.device)
    setCode("")
    notify(`${outcome.device.name} is paired with this browser`)
    paired?.()
  }
  const pair = (event: FormEvent) => {
    event.preventDefault()
    void runPairing(code)
  }

  // From the QR code: pair once, as soon as the connection is up.
  const autoPaired = useRef(false)
  useEffect(() => {
    if (!pairLink || autoPaired.current || readOnly || device.status !== "connected") return
    autoPaired.current = true
    void runPairing(pairLink.code, pairLink.id)
  })

  return (
    <section className="screen device-screen">
      <div className="screen-title">
        <div>
          <span className="eyebrow">Settings</span>
          <h1>Tommy device</h1>
        </div>
      </div>
      {readOnly && <p className="device-note">This tab is read-only. The device link runs in the other Tommy tab.</p>}

      <form className="settings-card" onSubmit={connect} aria-labelledby="connection-heading">
        <h2 id="connection-heading">
          Connection <small role="status">{connectionText(device.status, device.error)}</small>
        </h2>
        <fieldset className="device-choice">
          <legend>How the site reaches Tommy</legend>
          <label>
            <input type="radio" name="transport" checked={choice === "broker"} onChange={() => setChoice("broker")} disabled={readOnly} />
            MQTT broker (EMQX or HiveMQ Cloud)
          </label>
          <label>
            <input type="radio" name="transport" checked={choice === "local"} onChange={() => setChoice("local")} disabled={readOnly} />
            Simulator in this browser (no broker)
          </label>
        </fieldset>
        {choice === "broker" && (
          <>
            <label>
              Broker address
              <input
                value={host}
                onChange={event => setHost(event.target.value)}
                placeholder="abc123.eu-central-1.emqxsl.com"
                autoComplete="off"
                disabled={readOnly}
              />
            </label>
            <label>
              Username
              <input value={username} onChange={event => setUsername(event.target.value)} autoComplete="username" disabled={readOnly} />
            </label>
            <label>
              Password
              <input type="password" value={password} onChange={event => setPassword(event.target.value)} autoComplete="current-password" disabled={readOnly} />
              <small>Kept in this browser only. It is never part of the website.</small>
            </label>
          </>
        )}
        {problem && <p role="alert">{problem}</p>}
        <button className="primary-button" type="submit" disabled={readOnly}>
          <Link2 size={18} aria-hidden="true" />
          Connect
        </button>
        {choice === "local" && (
          <a className="secondary-button" href="#/simulator" target="_blank" rel="noopener">
            <MonitorSmartphone size={18} aria-hidden="true" />
            Open the simulator
          </a>
        )}
      </form>

      <form className="settings-card" onSubmit={pair} aria-labelledby="pair-heading">
        <h2 id="pair-heading">Pair a Tommy</h2>
        {pairLink && (
          <p role="status" className="device-note">
            {device.status === "connected"
              ? pairing
                ? `Pairing with ${pairLink.id}…`
                : `QR code from ${pairLink.id}.`
              : "Pairing finishes by itself once this browser is connected. Set up the connection above."}
          </p>
        )}
        <label>
          Code on Tommy&apos;s screen
          <input
            value={code}
            onChange={event => setCode(event.target.value)}
            inputMode="numeric"
            autoComplete="one-time-code"
            placeholder="482 913"
            disabled={readOnly}
          />
        </label>
        {pairProblem && <p role="alert">{pairProblem}</p>}
        <button className="primary-button" type="submit" disabled={readOnly || pairing || device.status !== "connected"}>
          <Cpu size={18} aria-hidden="true" />
          {pairing ? "Pairing…" : "Pair"}
        </button>
      </form>

      <section className="settings-card" aria-labelledby="devices-heading">
        <h2 id="devices-heading">Paired with this browser</h2>
        {device.devices.length === 0 ? (
          <p>No Tommy yet.</p>
        ) : (
          <ul className="device-list">
            {device.devices.map((paired, index) => (
              <li key={paired.id}>
                <span>
                  <b>{paired.name}</b>
                  <small>
                    {paired.id}
                    {index === 0 && ` · ${deviceStatusText[device.deviceStatus]}`}
                    {index > 0 && " · not in use"}
                  </small>
                </span>
                <button className="secondary-button" onClick={() => device.removeDevice(paired)} disabled={readOnly} aria-label={`Forget ${paired.name}`}>
                  <Trash2 size={18} aria-hidden="true" />
                  Forget
                </button>
              </li>
            ))}
          </ul>
        )}
      </section>
    </section>
  )
}
