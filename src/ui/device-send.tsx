import { Cable, Cpu, Send } from "lucide-react"
import { cableSupported } from "../device/cable"
import { lightText, sendStateText } from "../device/link"
import { sendStateFor, useDevice } from "./device"

const statusWords = { online: "online", offline: "offline", unknown: "status unknown" } as const

/** "Send to Tommy" on the Meeting screen, with the state in words. */
export function DeviceSendCard({ meetingId, disabled, openDevice }: { meetingId: string; disabled: boolean; openDevice: () => void }) {
  const device = useDevice()
  const state = sendStateFor(device.sendState, meetingId)
  if (!device.device)
    return (
      <section className="device-send" aria-label="Tommy device">
        <p role="status">Not paired</p>
        <button className="secondary-button" onClick={openDevice}>
          <Cpu size={18} aria-hidden="true" />
          Pair a Tommy
        </button>
      </section>
    )
  return (
    <section className={`device-send device-send-${state.kind}`} aria-label="Tommy device">
      <p>
        <b>{device.device.name}</b> · {device.status === "connected" ? statusWords[device.deviceStatus] : "not connected"}
      </p>
      <p role="status">{sendStateText(state)}</p>
      {device.status === "connected" && lightText(device.deviceStatus, state) && <p className="device-light">{lightText(device.deviceStatus, state)}</p>}
      <button className="primary-button" onClick={device.send} disabled={disabled || state.kind === "sending" || device.status !== "connected"}>
        <Send size={18} aria-hidden="true" />
        Send to Tommy
      </button>
      {/* Plan B without internet: only where the browser has Web Serial (Chrome, Edge). */}
      {cableSupported() && (
        <button className="secondary-button" onClick={() => void device.sendByCable()} disabled={disabled || state.kind === "sending"}>
          <Cable size={18} aria-hidden="true" />
          Send by cable
        </button>
      )}
    </section>
  )
}
