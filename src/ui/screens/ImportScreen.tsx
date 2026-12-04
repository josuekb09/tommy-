import { useEffect, useRef, useState } from "react"
import { ClipboardList } from "lucide-react"
import { decodeResults, parseImportQuery, type ImportPart } from "../../device/qr-links"
import { shouldAcknowledge } from "../../device/protocol"
import { routeQuery, type Notify } from "../hooks"
import { clock, repo } from "../runtime"

const PARTS_KEY = (key: string) => `tommy.import.${key}`

/** Keeps the parts scanned so far (one QR code per page load) and returns them all. */
function rememberPart(part: ImportPart): ImportPart[] {
  let saved: ImportPart[]
  try {
    saved = JSON.parse(localStorage.getItem(PARTS_KEY(part.key)) ?? "[]") as ImportPart[]
  } catch {
    saved = []
  }
  const parts = [...saved.filter(p => p.index !== part.index && p.count === part.count), part]
  localStorage.setItem(PARTS_KEY(part.key), JSON.stringify(parts))
  return parts
}

type View =
  { kind: "working" } | { kind: "waiting"; have: number; count: number } | { kind: "done"; saved: number; known: number; refused: string[] } | { kind: "bad" }

/**
 * #/import?d=…&p=1-2&k=…: the results QR code(s) shown by Tommy at the end of
 * the meeting. Each time is saved once (same rules as results over the broker),
 * then the report opens.
 */
export function ImportScreen({ readOnly, notify, openReport }: { readOnly: boolean; notify: Notify; openReport: () => void }) {
  const [view, setView] = useState<View>({ kind: "working" })
  // The next QR code may open in this same tab: only the hash changes.
  const [hash, setHash] = useState(() => window.location.hash)
  useEffect(() => {
    const changed = () => setHash(window.location.hash)
    window.addEventListener("hashchange", changed)
    return () => window.removeEventListener("hashchange", changed)
  }, [])
  const handled = useRef("")

  useEffect(() => {
    if (handled.current === hash || readOnly) return
    handled.current = hash
    void (async () => {
      const part = parseImportQuery(routeQuery())
      if (!part) return setView({ kind: "bad" })
      const parts = rememberPart(part)
      if (parts.length < part.count) return setView({ kind: "waiting", have: parts.length, count: part.count })
      const decoded = await decodeResults(parts)
      if (!decoded) return setView({ kind: "bad" })
      localStorage.removeItem(PARTS_KEY(part.key))
      let saved = 0
      let known = 0
      const refused: string[] = []
      for (const result of decoded.results) {
        const outcome = await repo.records.importDeviceResult(result, decoded.deviceId, clock())
        if (outcome.kind === "saved") saved++
        else if (shouldAcknowledge(outcome)) known++
        else refused.push(outcome.reason)
      }
      setView({ kind: "done", saved, known, refused })
      if (!refused.length) {
        notify(`${saved} ${saved === 1 ? "time" : "times"} from Tommy saved`)
        openReport()
      }
    })()
  }, [hash, readOnly, notify, openReport])

  return (
    <section className="screen import-screen">
      <div className="screen-title">
        <div>
          <span className="eyebrow">Report</span>
          <h1>Times from Tommy</h1>
        </div>
      </div>
      <div className="settings-card">
        {readOnly && <p role="alert">This tab is read-only. Open the link in the Tommy tab that is not read-only.</p>}
        {!readOnly && view.kind === "working" && <p role="status">Reading the QR code…</p>}
        {view.kind === "waiting" && (
          <p role="status">
            QR code {view.have} of {view.count} scanned. Scan the next QR code on Tommy&apos;s screen.
          </p>
        )}
        {view.kind === "bad" && <p role="alert">This QR code could not be read. Show the results again on Tommy and scan them once more.</p>}
        {view.kind === "done" && (
          <>
            <p role="status">
              {view.saved} {view.saved === 1 ? "time" : "times"} saved
              {view.known > 0 && `, ${view.known} already on this site`}.
            </p>
            {view.refused.map(reason => (
              <p role="alert" key={reason}>
                {reason}
              </p>
            ))}
            <button className="primary-button" onClick={openReport}>
              <ClipboardList size={18} aria-hidden="true" />
              Open the report
            </button>
          </>
        )}
      </div>
    </section>
  )
}
