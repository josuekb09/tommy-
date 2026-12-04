import { createContext, useCallback, useContext, useEffect, useMemo, useRef, useState, type ReactNode } from "react"
import { MqttClient, type MqttStatus } from "../cloud/mqtt"
import { brokerUrl, command, loadBroker, loadDevices, saveDevices, topicsFor, type PairedDevice } from "../cloud/devices"
import { DeviceLink, type DeviceStatus, type SendState } from "../device/link"
import { sendByCable, type SerialPortLike } from "../device/cable"
import type { DeviceResult, ImportOutcome } from "../device/protocol"
import { browserBus, createRouter, type Router, type Transport } from "../device/transport"
import { clock, repo } from "./runtime"
import type { AppData } from "./hooks"

/**
 * The site's one connection to the broker (or to the simulator bus) and its
 * link to the paired Tommy. Only the writer tab connects, so a result is
 * saved once.
 */

export type TransportChoice = "broker" | "local"
const CHOICE_KEY = "tommy.cloud.transport"

export const loadTransportChoice = (): TransportChoice => {
  try {
    return localStorage.getItem(CHOICE_KEY) === "local" ? "local" : "broker"
  } catch {
    return "broker"
  }
}
export const saveTransportChoice = (choice: TransportChoice) => {
  try {
    localStorage.setItem(CHOICE_KEY, choice)
  } catch {
    // storage unavailable: the choice lasts for this visit
  }
}

/** The broker connection the Timer set up on the Device page, or the in-browser bus for the simulator. */
export function createTransport(choice = loadTransportChoice()): Transport | undefined {
  if (choice === "local") return browserBus()
  const broker = loadBroker()
  return broker ? new MqttClient({ url: brokerUrl(broker), username: broker.username, password: broker.password }) : undefined
}

export const connectionText = (status: MqttStatus | "none", error: string) =>
  status === "none"
    ? "Not set up"
    : status === "connected"
      ? "Connected"
      : status === "connecting"
        ? "Connecting…"
        : status === "error"
          ? error
          : "Not connected"

type DeviceContextValue = {
  router?: Router
  status: MqttStatus | "none"
  error: string
  choice: TransportChoice
  devices: PairedDevice[]
  device?: PairedDevice
  sendState: SendState
  deviceStatus: DeviceStatus
  /** Sends the current meeting to the paired Tommy. */
  send: () => void
  /** Plan B: the programme over Tommy's USB cable (Web Serial). Only when cableSupported(). */
  sendByCable: () => Promise<void>
  reconnect: (choice?: TransportChoice) => void
  addDevice: (device: PairedDevice) => void
  removeDevice: (device: PairedDevice) => void
}

const DeviceContext = createContext<DeviceContextValue | undefined>(undefined)

/** Outside the provider (component tests, read-only views) the device link simply is not there. */
const absent: DeviceContextValue = {
  status: "none",
  error: "",
  choice: "broker",
  devices: [],
  sendState: { kind: "idle" },
  deviceStatus: "unknown",
  send: () => {},
  sendByCable: async () => {},
  reconnect: () => {},
  addDevice: () => {},
  removeDevice: () => {},
}

export function useDevice(): DeviceContextValue {
  return useContext(DeviceContext) ?? absent
}

export function DeviceProvider({
  data,
  enabled,
  onResult,
  children,
}: {
  data: AppData | undefined
  enabled: boolean
  onResult: (outcome: ImportOutcome, result: DeviceResult) => void
  children: ReactNode
}) {
  const [choice, setChoice] = useState(loadTransportChoice)
  const [generation, setGeneration] = useState(0)
  const [devices, setDevices] = useState(loadDevices)
  const device = devices[0]
  const [, setTick] = useState(0)
  const dataRef = useRef(data)
  const onResultRef = useRef(onResult)
  useEffect(() => {
    dataRef.current = data
    onResultRef.current = onResult
  })

  // Built here, connected in the effect below: creating them has no side effect.
  const router = useMemo(() => {
    void generation // "Connect" again builds a new connection
    const transport = enabled ? createTransport(choice) : undefined
    return transport && createRouter(transport)
  }, [enabled, choice, generation])
  const [status, setStatus] = useState<{ router?: Router; status: MqttStatus; error: string }>({ status: "idle", error: "" })

  useEffect(() => {
    if (!router) return
    const off = router.onStatus((next, error) => setStatus({ router, status: next, error }))
    router.transport.connect()
    return () => {
      off()
      router.transport.close()
    }
  }, [router])

  const link = useMemo(
    () =>
      router && device
        ? new DeviceLink({
            router,
            device,
            store: localStorage,
            now: clock,
            importResult: (result, deviceId, receivedAt) => repo.records.importDeviceResult(result, deviceId, receivedAt),
            applyAgenda: event => repo.meetings.applyDeviceAgenda(event),
          })
        : undefined,
    [router, device],
  )
  useEffect(() => {
    if (!link) return
    const off = link.subscribe(() => setTick(tick => tick + 1))
    const offResults = link.listenResults((outcome, result) => onResultRef.current(outcome, result))
    link.start()
    return () => {
      off()
      offResults()
      link.close()
    }
  }, [link])

  const send = useCallback(() => {
    const current = dataRef.current
    if (!link || !current?.meeting) return
    link.sendMeeting({ meeting: current.meeting, rules: current.rules, clubProfiles: current.clubProfiles, title: current.club?.name })
  }, [link])
  const sendCable = useCallback(async () => {
    const current = dataRef.current
    if (!link || !current?.meeting) return
    const serial = (navigator as Navigator & { serial?: { requestPort(): Promise<SerialPortLike> } }).serial
    if (!serial) return
    let port: SerialPortLike
    try {
      port = await serial.requestPort()
    } catch {
      return // the Timer closed the port chooser
    }
    const prepared = link.prepare({ meeting: current.meeting, rules: current.rules, clubProfiles: current.clubProfiles, title: current.club?.name })
    if (!prepared.ok) return void link.cableOutcome(prepared)
    link.cableOutcome(await sendByCable(port, prepared.json, prepared))
  }, [link])
  const shown: { status: MqttStatus | "none"; error: string } = !router
    ? { status: "none", error: "" }
    : status.router === router
      ? status
      : { status: "connecting", error: "" }

  const value = useMemo<DeviceContextValue>(
    () => ({
      router,
      status: shown.status,
      error: shown.error,
      choice,
      devices,
      device,
      sendState: link?.sendState ?? { kind: "idle" },
      deviceStatus: link?.deviceStatus ?? "unknown",
      send,
      sendByCable: sendCable,
      reconnect: next => {
        if (next) {
          saveTransportChoice(next)
          setChoice(next)
        }
        setGeneration(g => g + 1)
      },
      addDevice: added => {
        const list = [added, ...devices.filter(d => d.id !== added.id)]
        saveDevices(list)
        setDevices(list)
      },
      removeDevice: removed => {
        router?.publish(topicsFor(removed.id).cmd, command(removed.token, "unpair"))
        const list = devices.filter(d => d.id !== removed.id)
        saveDevices(list)
        setDevices(list)
      },
    }),
    // link.sendState changes are picked up through the tick above.
    // eslint-disable-next-line react-hooks/exhaustive-deps
    [router, shown.status, shown.error, choice, devices, device, link, send, sendCable, link?.sendState, link?.deviceStatus],
  )
  return <DeviceContext.Provider value={value}>{children}</DeviceContext.Provider>
}

/** The send state for the current meeting: a "loaded" for another meeting does not count. */
export function sendStateFor(state: SendState, meetingId: string): SendState {
  if (state.kind === "idle" || state.meetingId === undefined) return state
  return state.meetingId === meetingId ? state : { kind: "idle" }
}
