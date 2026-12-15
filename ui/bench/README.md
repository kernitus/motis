# MOTIS browser benchmark

From `motis/ui`, prepare the production build with the repository's `pnpm -r build` command. Run the benchmark with the project's installed Playwright Chromium.

```sh
pnpm exec playwright test --config bench/playwright.config.ts --repeat-each=3
```

The runner starts a temporary Vite preview on `127.0.0.1:4174` and reuses the built UI. It runs one browser scenario at a time to limit contention. API and tile responses come from local synthetic fixtures. Playwright blocks external HTTP requests and service workers.

- Search records geocodes and plans when choosing two stops, switching from Connections to Timetable and back, and crossing a minute boundary.
- Departures loads 10 and 100 rows in separate browser contexts. All departures share a minute, which lets the API return a batch larger than the requested page size. The sample starts just before releasing the held response and ends after the final row attaches and the browser lays it out. It records wall time, Chromium renderer task, style and layout time, and added DOM elements. It then records requests for one refresh and a tab round trip, and reports whether the first row's element survived the refresh.
- The map measures elapsed milliseconds from navigation until the opening actions and the initial map, rentals and stops responses finish. It times a keyboard pan through completion of a stops request with changed bounds, then enabling the trip overlay through completion of a trips request for those bounds. The measurements include Playwright actions and local fixture delivery. They exclude screenshot capture. Empty vector tiles and overlay data leave tile decoding, overlay processing and GPU frame rate unmeasured.

Each scenario prints a JSON record. Compare medians across repetitions on the same machine and browser. Wall time includes fixture delivery and Playwright's observation of the DOM, so treat it as a local comparison. Search and departure request counts cover their own endpoints and map initialisation. The mobile profile emulates a phone in Chromium on the same host.

Screenshots are saved under `test-results/bench`. Set `--output /path/to/directory` to capture a separate run. Measurements exclude compilation, preview startup and screenshot capture.
