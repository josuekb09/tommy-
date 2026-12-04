import { useCallback, useEffect, useMemo, useState } from "react"
import { ClipboardList, Clock3, ListOrdered, Settings2 } from "lucide-react"
import { routeQuery, useAppData, useRoute, useWriterLock, type Route } from "./hooks"
import { MeetingScreen } from "./screens/MeetingScreen"
import { PrintLog } from "./screens/PrintLog"
import { ReportScreen } from "./screens/ReportScreen"
import { SettingsScreen } from "./screens/SettingsScreen"
import { TimerScreen } from "./screens/TimerScreen"
import { SpeakerView } from "./screens/SpeakerView"
import { DeviceScreen } from "./screens/DeviceScreen"
import { SimulatorScreen } from "./screens/SimulatorScreen"
import { ImportScreen } from "./screens/ImportScreen"
import { parsePairQuery } from "../device/qr-links"
import { DeviceProvider } from "./device"
import { orderedItems, personLabel } from "../engine/agenda"
import type { DeviceResult, ImportOutcome } from "../device/protocol"
import { useSpeakerFeed } from "./speaker-feed"
import { explainSignals } from "../engine/explain"
import { formatClock, profileLibrary } from "../engine/profiles"

const navigation: { route: Route; label: string; Icon: typeof Clock3 }[] = [
  { route: "meeting", label: "Meeting", Icon: ListOrdered },
  { route: "timer", label: "Timer", Icon: Clock3 },
  { route: "report", label: "Report", Icon: ClipboardList },
  { route: "settings", label: "Settings", Icon: Settings2 },
]

export default function App() {
  const [route, go] = useRoute()
  // Speaker-facing windows only display frames from the Timer window: no data, no lock, no navigation.
  if (route === "speaker" || route === "zoom") return <SpeakerView mode={route} />
  // The simulator is a device of its own: it never reads or writes the Timer's data.
  if (route === "simulator") return <SimulatorScreen />
  return <TimerApp route={route} go={go} />
}

function TimerApp({ route, go }: { route: Route; go: (route: Route) => void }) {
  const data = useAppData()
  const lock = useWriterLock()
  const readOnly = lock !== "owner"
  const [selectedId, setSelectedId] = useState<string>()
  const [explaining, setExplaining] = useState(false)
  const explanation = useMemo(() => (explaining && data ? explainSignals(data.rules, profileLibrary(data.clubProfiles)) : null), [explaining, data])
  useSpeakerFeed(data?.meeting ? { ...data, meeting: data.meeting } : undefined, selectedId, explanation)
  const [toast, setToast] = useState<{ message: string; action?: { label: string; onClick: () => void } }>()
  const notify = useCallback((message: string, action?: { label: string; onClick: () => void }) => setToast({ message, ...(action && { action }) }), [])
  useEffect(() => {
    if (!toast) return
    // A toast with an Undo button stays visible longer: the Timer needs the time to spot it and tap it.
    const id = setTimeout(() => setToast(undefined), toast.action ? 6_000 : 2_500)
    return () => clearTimeout(id)
  }, [toast])

  const theme = data?.settings.theme ?? "system"
  useEffect(() => {
    const media = matchMedia("(prefers-color-scheme: dark)")
    const apply = () => (document.documentElement.dataset.theme = theme === "system" ? (media.matches ? "dark" : "light") : theme)
    apply()
    media.addEventListener("change", apply)
    return () => media.removeEventListener("change", apply)
  }, [theme])

  if (!data?.meeting)
    return (
      <main className="app-shell">
        <p role="status">Loading Tommy…</p>
      </main>
    )
  const ready = { ...data, meeting: data.meeting }
  /** What the Timer is told when Tommy sends a time. */
  const resultMessage = (outcome: ImportOutcome, result: DeviceResult) => {
    const item = orderedItems(ready.meeting).find(candidate => candidate.id === result.itemId)
    const who = item ? personLabel(item) : "a speaker"
    if (outcome.kind === "saved") return notify(`Time from Tommy saved: ${who}, ${formatClock(outcome.record.elapsedMs)}`)
    if (outcome.kind === "conflict" || outcome.kind === "rejected") notify(outcome.reason)
  }
  // The printable Timer's log is a page of its own: no header, banners or navigation.
  if (route === "print") return <PrintLog data={ready} back={() => go("report")} />

  return (
    <DeviceProvider data={ready} enabled={!readOnly} onResult={resultMessage}>
      <main className="app-shell">
        <header className="app-header">
          <a className="brand-logo" href="#/timer" aria-label="Tommy timer">
            <img className="logo-light" src="/tommy-logo-animated-light.svg" alt="Tommy" />
            <img className="logo-dark" src="/tommy-logo-animated-dark.svg" alt="" />
          </a>
        </header>
        {lock === "other" && (
          <p className="app-banner" role="alert">
            Tommy is open in another tab. This tab is read-only until you close the other one.
          </p>
        )}
        {route === "meeting" && (
          <MeetingScreen
            data={ready}
            openDevice={() => go("device")}
            readOnly={readOnly}
            notify={notify}
            open={id => {
              setSelectedId(id)
              go("timer")
            }}
          />
        )}
        {route === "timer" && (
          <TimerScreen
            data={ready}
            readOnly={readOnly}
            selectedId={selectedId}
            select={setSelectedId}
            notify={notify}
            openMeeting={() => go("meeting")}
            explaining={explaining}
            setExplaining={setExplaining}
          />
        )}
        {route === "report" && <ReportScreen data={ready} notify={notify} openPrint={() => go("print")} />}
        {route === "settings" && <SettingsScreen data={ready} readOnly={readOnly} notify={notify} openDevice={() => go("device")} />}
        {route === "device" && <DeviceScreen readOnly={readOnly} notify={notify} />}
        {route === "pair" && <DeviceScreen readOnly={readOnly} notify={notify} pairLink={parsePairQuery(routeQuery())} paired={() => go("device")} />}
        {route === "import" && <ImportScreen readOnly={readOnly} notify={notify} openReport={() => go("report")} />}
        <nav className="bottom-nav" aria-label="Primary navigation">
          {navigation.map(({ route: target, label, Icon }) => {
            // The Device page is part of Settings.
            const current =
              route === target || ((route === "device" || route === "pair") && target === "settings") || (route === "import" && target === "report")
            return (
              <button key={target} className={current ? "active" : ""} aria-current={current ? "page" : undefined} onClick={() => go(target)}>
                <Icon size={20} aria-hidden="true" />
                <span>{label}</span>
              </button>
            )
          })}
        </nav>
        {toast && (
          <div className="toast" role="status">
            <span className="toast-message">{toast.message}</span>
            {toast.action && (
              <button
                className="toast-action"
                onClick={() => {
                  toast.action!.onClick()
                  setToast(undefined)
                }}
              >
                {toast.action.label}
              </button>
            )}
          </div>
        )}
      </main>
    </DeviceProvider>
  )
}
