import { defineConfig } from "@playwright/test"

/** Smoke test of the deployed site: npm run test:live (LIVE_URL overrides the production URL). */
export default defineConfig({
  testDir: "./tests/live",
  timeout: 90_000,
  retries: 1,
  use: { baseURL: process.env.LIVE_URL ?? "https://tommy-21n.pages.dev", headless: true, screenshot: "only-on-failure" },
})
