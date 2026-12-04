import { expect, test, type Page } from "@playwright/test"
import { nav } from "./helpers"

// Phase 4 on the simulator (docs/DEVICE_PROTOCOL.md): QR pairing, connection light,
// welcome, changes made on Tommy, the next-signal hint, results by QR code,
// "Ready for tonight" and rehearsal mode. Same in-browser bus as device.spec.ts.
test.use({ serviceWorkers: "block" })

const qr = (page: Page, name: string) => page.getByRole("img", { name }).getAttribute("data-qr")

async function connectSite(site: Page) {
  await site.goto("/#/device")
  await site.getByLabel("Simulator in this browser (no broker)").check()
  await site.getByRole("button", { name: "Connect" }).click()
  await expect(site.getByRole("heading", { name: /^Connection/ })).toContainText("Connected")
}

test("QR pairing → + Guest reaches the meeting → Amber hint → results by QR code open the report", async ({ page: site, context }) => {
  await connectSite(site)
  const device = await context.newPage()
  await device.clock.install({ time: new Date("2026-11-04T19:10:00Z") })
  await device.goto("/#/simulator")
  await expect(device.getByRole("status")).toHaveText("Connected")
  await expect(device.locator(".sim-light")).toContainText("blue, breathing")

  // 1. Scanning the pairing QR code opens the site, which pairs by itself.
  const pairUrl = (await qr(device, "Pairing QR code"))!
  expect(pairUrl).toMatch(/\/#\/pair\?code=\d{6}&id=sim-/)
  await site.goto(pairUrl)
  await expect(site.getByRole("region", { name: "Paired with this browser" })).toContainText("Tommy simulator")
  await expect(site).toHaveURL(/#\/device$/)
  await expect(device.getByRole("img", { name: "Pairing QR code" })).toHaveCount(0)

  // 2. A meeting with one speaker and Table Topics, sent to Tommy.
  await nav(site, "Meeting")
  await site.getByRole("button", { name: "Add to Prepared speeches" }).click()
  await site.getByRole("dialog").getByLabel("Name").fill("Ada Speaker")
  await site.getByRole("dialog").getByRole("button", { name: "Add to agenda" }).click()
  // Saved before sending (otherwise the agenda can still look empty).
  await expect(site.getByRole("dialog")).toHaveCount(0)
  await expect(site.getByText("Ada Speaker").first()).toBeVisible()
  const tommy = site.getByRole("region", { name: "Tommy device" })
  // Plan B by cable only where Web Serial exists.
  const serial = await site.evaluate(() => "serial" in navigator)
  await expect(tommy.getByRole("button", { name: "Send by cable" })).toHaveCount(serial ? 1 : 0)
  await site.getByRole("button", { name: "Send to Tommy" }).first().click()
  await expect(tommy.getByRole("status")).toHaveText("Loaded on Tommy ✓ (rev 1)")
  await expect(tommy).toContainText("white light")
  await expect(device.getByLabel("Welcome screen")).toContainText(/^Good evening · .+ · 1 speaker · Ready$/)

  // 3. "+ Guest" on Tommy: a Table Topics guest appears in the meeting, acknowledged.
  await device.getByRole("button", { name: "+ Guest" }).click()
  await expect(device.getByRole("region", { name: "Queue" })).toContainText("Guest 1")
  await expect(site.getByText("Guest 1", { exact: true }).first()).toBeVisible()
  await expect(device.locator(".sim-header")).not.toContainText("agenda change")

  // 4. Timer's screen: the next signal; the front screen never shows it.
  await device
    .getByRole("region", { name: "Queue" })
    .getByRole("button", { name: /^Ada Speaker/ })
    .click()
  await device.getByRole("button", { name: "Start" }).click()
  await device.clock.fastForward("05:00")
  await expect(device.getByLabel("Next signal")).toHaveText(/^Amber in (1:00|0:5\d)$/)
  await expect(device.locator(".sim-front")).not.toContainText(" in ")
  await device.getByRole("button", { name: "Stop" }).click()
  await expect(site.getByRole("status").filter({ hasText: "Time from Tommy saved" })).toContainText("Ada Speaker, 5:00")

  // 5. Results by QR code: the link imports (already there: no duplicate) and opens the report.
  await device.getByRole("button", { name: "Results by QR code" }).click()
  const resultsUrl = (await qr(device, "Results QR code 1 of 1"))!
  expect(resultsUrl).toMatch(/\/#\/import\?d=[\w-]+&p=1-1&k=\w+$/)
  await site.goto(resultsUrl)
  await expect(site).toHaveURL(/#\/report$/)
  const line = site.locator(".report-line", { has: site.getByText("Ada Speaker", { exact: true }) })
  await expect(line).toContainText("5:00")
  await expect(site.locator(".report-line", { hasText: "Ada Speaker" })).toHaveCount(1)
})

test("a damaged results link says so", async ({ page }) => {
  await page.goto("/#/import?d=AAAA&p=1-1&k=zzz")
  await expect(page.getByRole("alert")).toContainText("could not be read")
})

test("Ready for tonight and rehearsal mode, without a programme", async ({ page: site, context }) => {
  await connectSite(site)
  const device = await context.newPage()
  await device.clock.install({ time: new Date("2026-11-04T19:10:00Z") })
  await device.goto("/#/simulator")
  await expect(device.getByRole("status")).toHaveText("Connected")

  await device.getByRole("button", { name: "Ready for tonight" }).click()
  const check = device.getByRole("region", { name: "Ready for tonight" })
  await expect(check).toContainText("Wi-Fi: connected")
  await expect(check).toContainText("Programme: none yet")
  await expect(check).toContainText(/LED test: green/i)
  await expect(device.locator(".sim-front")).toHaveClass(/signal-green/)
  await device.clock.fastForward(3000)
  await expect(check).toContainText("LED test: done")

  await device.getByRole("button", { name: "2 to 3 min" }).click()
  await device.getByRole("button", { name: "Start" }).click()
  await device.clock.fastForward("02:10")
  await expect(device.locator(".sim-front")).toHaveClass(/signal-green/)
  await expect(device.getByLabel("Next signal")).toHaveText(/^Amber in 0:[12]\d$/)
  await device.getByRole("button", { name: "Stop" }).click()
  // Rehearsals are never sent to the site.
  await expect(device.locator(".sim-header")).not.toContainText("waiting for the site")
})

test("EMQX broker: the site connects on wss://<host>:8084/mqtt; an unknown broker is refused in words", async ({ page }) => {
  const urls: string[] = []
  // No real broker in tests: the WebSocket is intercepted and never reaches the network.
  await page.routeWebSocket(/emqxsl\.com|hivemq\.cloud/, ws => void urls.push(ws.url()))
  await page.goto("/#/device")
  await page.getByLabel("MQTT broker (EMQX or HiveMQ Cloud)").check()
  await page.getByLabel("Broker address").fill("broker.example.com")
  await page.getByRole("button", { name: "Connect" }).click()
  await expect(page.getByRole("alert")).toContainText("EMQX Cloud")

  await page.getByLabel("Broker address").fill("wss://G17BCDBE.aka.eu-central-1.emqxsl.com:8084/mqtt")
  await page.getByLabel("Username").fill("site")
  await page.getByLabel("Password").fill("secret")
  await page.getByRole("button", { name: "Connect" }).click()
  await expect(page.getByLabel("Broker address")).toHaveValue("g17bcdbe.aka.eu-central-1.emqxsl.com")
  await expect.poll(() => urls[0]).toBe("wss://g17bcdbe.aka.eu-central-1.emqxsl.com:8084/mqtt")
})
