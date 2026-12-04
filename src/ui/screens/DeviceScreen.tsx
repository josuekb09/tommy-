import { useState, type FormEvent } from "react"
import { Cpu, Link2, MonitorSmartphone, Trash2 } from "lucide-react"
import { browserName, cleanHost, isValidHost, loadBroker, saveBroker } from "../../cloud/devices"
import { pairWithDevice } from "../../device/pairing"
import { connectionText, useDevice, type TransportChoice } from "../device"
import type { Notify } from "../hooks"
import { clock } from "../runtime"

const deviceStatusText = { online: "Online", offline: "Offline", unknown: "Status unknown" } as const

/** Connect to the broker, pair a Tommy, see its state. The broker login stays in this browser. */
export function DeviceScreen({ readOnly, notify }: { readOnly: boolean; notify: Notify }) {
  const device = useDevice()
  const saved = loadBroker()
  const [choice, setChoice] = useState<TransportChoice>(device.choice)
  const [host, setHost] = useState(saved?.host ?? "")
  const [username, setUsername] = useState(saved?.username ?? "")
  const [password, setPassword] = useState(saved?.password ?? "")
  const [problem, setProblem] = useState("")
  const [code, setCode] = useState("")
  const [pairing, setPairing] = useState(false)
  const [pairProblem, setPairProblem] = useState("")

  const connect = (event: FormEvent) => {
    event.preventDefault()
    setProblem("")
    if (choice === "broker") {
      const clean = cleanHost(host)
      if (!isValidHost(clean)) return setProblem("Type the broker address, for example abc123.s1.eu.hivemq.cloud.")
      saveBroker({ host: clean, username: username.trim(), password })
      setHost(clean)
    }
    device.reconnect(choice)
  }

  const pair = async (event: FormEvent) => {
    event.preventDefault()
    if (!device.router) return setPairProblem("Connect first.")
    setPairing(true)
    setPairProblem("")
    const outcome = await pairWithDevice(device.router, code, { browserName: browserName(navigator.userAgent), now: clock })
    setPairing(false)
    if (!outcome.ok) return setPairProblem(outcome.reason)
    device.addDevice(outcome.device)
    setCode("")
    notify(`${outcome.device.name} is paired with this browser`)
  }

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
            HiveMQ Cloud broker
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
                placeholder="abc123.s1.eu.hivemq.cloud"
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
