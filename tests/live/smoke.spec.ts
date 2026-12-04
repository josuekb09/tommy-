import { expect, test, type Page } from "@playwright/test"

// Smoke test of the deployed site (npm run test:live), run after every release.
// It only uses this browser's own storage: nothing is sent to the agenda API or a broker.
test.use({ serviceWorkers: "block" })

const nav = (page: Page, name: "Meeting" | "Timer" | "Report" | "Settings") =>
  page.getByRole("navigation", { name: "Primary navigation" }).getByRole("button", { name, exact: true }).click()

function watchErrors(page: Page) {
  const errors: string[] = []
  page.on("console", message => message.type() === "error" && errors.push(message.text()))
  page.on("pageerror", error => errors.push(error.message))
  return errors
}

test("loads, times a speech, shows it in the report, and opens the Device page and the simulator", async ({ page }) => {
  const errors = watchErrors(page)
  await page.clock.install({ time: new Date("2026-10-24T18:00:00Z") })
  await page.goto("/")
  await expect(page.getByRole("navigation", { name: "Primary navigation" })).toBeVisible()

  // The scan entry point is there (not used: it would call the agenda API).
  await nav(page, "Meeting")
  await page.getByRole("button", { name: "New meeting" }).click()
  await expect(page.getByRole("button", { name: /^Scan a printed agenda/ })).toBeVisible()
  await page.getByRole("button", { name: "Close new meeting" }).click()

  // Timer: one speech of 6:12.
  await page.getByRole("button", { name: "Add to Prepared speeches" }).click()
  await page.getByLabel("Name").fill("Live Check")
  await page.getByRole("button", { name: "Add to agenda" }).click()
  await page.getByRole("button", { name: /^Live Check/ }).click()
  await expect(page.locator("#timer-person")).toHaveText("Live Check")
  await page.getByRole("button", { name: "Start", exact: true }).click()
  await page.clock.runFor(372_000)
  await page.getByRole("button", { name: "Stop", exact: true }).click()
  await expect(page.getByText(/^Recorded \d/)).toBeVisible()

  // Report.
  await nav(page, "Report")
  const line = page.locator(".report-line", { has: page.getByText("Live Check", { exact: true }) })
  await expect(line).toContainText("6:12")
  await expect(line).toContainText("Within time")

  // Device page and simulator.
  await page.goto("/#/device")
  await expect(page.getByRole("heading", { name: /^Connection/ })).toBeVisible()
  await page.goto("/#/simulator")
  await expect(page.getByRole("heading", { name: "Tommy simulator" })).toBeVisible()
  // A fresh browser has no connection yet: the simulator says how to set one up.
  await expect(page.getByRole("status").or(page.getByRole("alert")).first()).toBeVisible()

  expect(errors).toEqual([])
})
