import { expect, test, type Page } from "@playwright/test"
import { reviewSample } from "../../src/engine/import/samples"
import { nav } from "./helpers"

// Site and simulated Tommy are two pages of one browser, linked by the in-browser bus
// (BroadcastChannel + retained messages in localStorage): the protocol of
// docs/DEVICE_PROTOCOL.md without any broker. Service workers are blocked so the
// scan route sees the request.
test.use({ serviceWorkers: "block" })

const PNG = Buffer.from("iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAYAAAAfFcSJAAAADUlEQVR42mP8z8BQDwAEhQGAhKmMIQAAAABJRU5ErkJggg==", "base64")
const retained = (page: Page) => page.evaluate(() => JSON.parse(localStorage.getItem("tommy.bus.retained") ?? "{}") as Record<string, string>)

test("scan → send to Tommy → time on the simulator → the time is in the report", async ({ page: site, context }) => {
  await site.route("**/api/parse-agenda", route =>
    route.fulfill({ json: { agenda: reviewSample, model: "recorded", usage: { inputTokens: 1, outputTokens: 1, thoughtTokens: 0 }, ms: 5 } }),
  )
  await site.goto("/")

  // 1. Connect the site to the simulator bus.
  await nav(site, "Settings")
  await site.getByRole("button", { name: "Set up Tommy" }).click()
  await site.getByLabel("Simulator in this browser (no broker)").check()
  await site.getByRole("button", { name: "Connect" }).click()
  await expect(site.getByRole("heading", { name: /^Connection/ })).toContainText("Connected")

  // 2. The simulated Tommy shows a pairing code; the Timer types it on the site.
  const device = await context.newPage()
  await device.clock.install({ time: new Date("2026-11-04T19:10:00Z") })
  await device.goto("/#/simulator")
  await expect(device.getByRole("status")).toHaveText("Connected")
  const code = (await device.getByRole("region", { name: "Pairing code" }).locator("b").textContent())!
  await site.getByLabel("Code on Tommy's screen").fill(code)
  await site.getByRole("button", { name: "Pair", exact: true }).click()
  await expect(site.getByRole("region", { name: "Paired with this browser" })).toContainText("Tommy simulator")
  await expect(device.getByRole("region", { name: "Pairing code" })).toHaveCount(0)
  expect(Object.keys(await retained(site)).filter(topic => topic.startsWith("tommy/pair/"))).toEqual([])

  // 3. Scan the agenda, confirm it, and send it from the toast.
  await nav(site, "Meeting")
  await expect(site.getByRole("region", { name: "Tommy device" })).toContainText("Not sent yet")
  await site.getByRole("button", { name: "New meeting" }).click()
  await site.getByRole("button", { name: /^Scan a printed agenda/ }).click()
  await site.getByLabel("Agenda pages").setInputFiles({ name: "agenda.png", mimeType: "image/png", buffer: PNG })
  await site.getByRole("button", { name: "Read the agenda" }).click()
  await site.getByLabel("Name for Speaker (Speaker 2) at 19:20").fill("Ben Byte")
  await site.getByLabel("Name for Speaker (Speaker 2) at 19:20").blur()
  await site.getByRole("button", { name: "Keep as read" }).click()
  await site.getByRole("button", { name: "Use this agenda" }).click()
  await site.getByRole("button", { name: "Send to Tommy" }).first().click()
  await expect(site.getByRole("region", { name: "Tommy device" }).getByRole("status")).toHaveText("Loaded on Tommy ✓ (rev 1)")
  // Loaded into Tommy's flash: names and token no longer wait on the broker.
  expect(Object.keys(await retained(site)).filter(topic => topic.endsWith("/meeting"))).toEqual([])

  // 4. On Tommy: the queue, Start, the signals (word + icon + colour), Stop.
  const queue = device.getByRole("region", { name: "Queue" })
  await expect(queue.getByRole("listitem")).toHaveCount(4)
  await queue.getByRole("button", { name: /^Ben Byte/ }).click()
  await device.getByRole("button", { name: "Start" }).click()
  const front = device.locator(".sim-front")
  await expect(front).toHaveAccessibleName("Front screen: ready")
  await device.clock.fastForward("05:00")
  await expect(front).toHaveAccessibleName("Front screen: green")
  await expect(front).toHaveClass(/signal-green/)
  await device.clock.fastForward("01:10")
  await expect(front).toHaveAccessibleName("Front screen: amber")
  await expect(front).toContainText("AMBER")
  await device.getByRole("button", { name: "Stop" }).click()
  await expect(queue.getByRole("button", { name: /^Ben Byte/ })).toContainText("6:10")

  // 5. The site saves the time, acknowledges it, and the report shows it.
  await expect(site.getByRole("status").filter({ hasText: "Time from Tommy saved" })).toHaveText("Time from Tommy saved: Ben Byte, 6:10")
  // result_ack emptied Tommy's flash queue. (A <header> inside <main> has no banner role.)
  await expect(device.locator(".sim-header")).toContainText("Connected")
  await expect(device.locator(".sim-header")).not.toContainText("waiting for the site")
  await nav(site, "Report")
  const line = site.locator(".report-line", { has: site.getByText("Ben Byte", { exact: true }) })
  await expect(line).toContainText("6:10")
  await expect(line).toContainText("Within time")
})

test("Tommy offline: the programme waits on the broker and loads when Tommy connects", async ({ page: site, context }) => {
  await site.goto("/#/device")
  await site.getByLabel("Simulator in this browser (no broker)").check()
  await site.getByRole("button", { name: "Connect" }).click()
  const device = await context.newPage()
  await device.goto("/#/simulator")
  const code = (await device.getByRole("region", { name: "Pairing code" }).locator("b").textContent())!
  await site.getByLabel("Code on Tommy's screen").fill(code)
  await site.getByRole("button", { name: "Pair", exact: true }).click()
  await expect(site.getByRole("region", { name: "Paired with this browser" })).toContainText("Online")
  await device.close() // the simulator says "offline", like the device's last will

  await nav(site, "Meeting")
  await site.getByRole("button", { name: "Add to Prepared speeches" }).click()
  await site.getByRole("dialog").getByLabel("Name").fill("Ada Speaker")
  await site.getByRole("dialog").getByRole("button", { name: "Add to agenda" }).click()
  // Saved before sending (otherwise the agenda can still look empty).
  await expect(site.getByRole("dialog")).toHaveCount(0)
  await expect(site.getByText("Ada Speaker").first()).toBeVisible()
  await site.getByRole("button", { name: "Send to Tommy" }).click()
  const status = site.getByRole("region", { name: "Tommy device" }).getByRole("status")
  await expect(status).toHaveText("Tommy is offline: the programme is waiting and will load as soon as it connects", { timeout: 15_000 })
  expect(Object.keys(await retained(site)).filter(topic => topic.endsWith("/meeting"))).toHaveLength(1)

  const again = await context.newPage()
  await again.goto("/#/simulator")
  await expect(again.getByRole("region", { name: "Queue" })).toContainText("Ada Speaker")
  await expect(status).toHaveText("Loaded on Tommy ✓ (rev 1)")
  expect(Object.keys(await retained(site)).filter(topic => topic.endsWith("/meeting"))).toEqual([])
})
