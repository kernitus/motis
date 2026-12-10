# Setting up a server from a development build

## Build and run MOTIS with bundled UI

1. Build `motis`. Refer to the respective documentation if necessary:
   - [for Linux](linux-dev-setup.md)
   - [for Windows](windows-dev-setup.md)
   - [for macOS](macos-dev-setup.md)


2. Build the UI:
    ```shell
    motis$ cd ui
    motis/ui$ pnpm install
    motis/ui$ pnpm -r build
    ```

3. Download OpenStreetMap and timetable datasets and place them in the build folder of `motis`:
    ```shell
    motis/build$ wget https://github.com/motis-project/test-data/raw/aachen/aachen.osm.pbf
    motis/build$ wget https://opendata.avv.de/current_GTFS/AVV_GTFS_Masten_mit_SPNV.zip
    ```

4. Run `motis config` on the downloaded datasets to create a config file:
    ```shell
    motis/build$ ./motis config aachen.osm.pbf AVV_GTFS_Masten_mit_SPNV.zip
    ```

5. Run `motis import` and then start the server using `motis server`:
    ```shell
    motis/build$ ./motis import
    motis/build$ ./motis server
    ```

6. Open `localhost:8080` in a browser to see if everything is working.

## Run backend and UI dev server together

Run backend from your development build and UI in watch mode:

1. Start MOTIS backend:
    ```shell
    motis/build$ ./motis server
    ```

2. In a second terminal, start the UI dev server:
    ```shell
    motis/ui$ pnpm dev
    ```

3. Open the UI with an explicit backend target:
    - `http://localhost:5173/?motis=http://localhost:8080`
    - if Vite uses another port, adapt accordingly
    - for UI-only changes you can also point to a live backend, e.g. `?motis=https://api.transitous.org`

### Irish real-time feeds

The example attaches NTA trip updates, vehicle positions and service alerts to the same Irish timetable. For local development, the feed helper rotates through the three feeds using one dedicated token. It waits 65 seconds before each request, including the first, and caches each response in memory. Each feed refreshes about every 3 minutes and 15 seconds. Local MOTIS instances can share the cache. [Irish configuration](examples/ireland.yml) · [NTA fair usage policy](https://developer.nationaltransport.ie/usagepolicy)

From the repository root, start the helper with a file containing one token on a single line. Keep the token outside the UI directory.

```sh
python3 tools/nta_dev_feeds.py < /path/to/nta-token
```

For a bounded test, add `--capture /path/to/new-directory`. The helper requests each feed once, saves the original `Vehicles.pb`, `TripUpdates.pb` and `alerts.pb` files for replay and exits. An incomplete capture returns a non-zero exit status and keeps the files already saved.

Place the Irish map extract (`region.osm.pbf`), the NTA timetable (`GTFS_All.zip`) and the MOTIS `tiles-profiles` directory in the import directory. Run the following commands there with `motis` on your path. [NTA timetable](https://www.transportforireland.ie/transitData/Data/GTFS_All.zip)

```sh
motis import -c /path/to/motis/docs/examples/ireland.yml
motis server
```

Open the dev UI at [localhost:5173](http://localhost:5173/?motis=18765). The information icon beside an affected departure opens the notice. Journey details also show alerts for the selected service and stops.

### Irish journey fares

To add fares, generate a separate timetable ZIP from the NTA national timetable. Run this from the MOTIS repository with Python 3.11 or later. [NTA timetable and attribution](https://data.gov.ie/en_GB/dataset/nta-gtfs)

```sh
python3 tools/irish_fares.py /path/to/GTFS_All.zip /path/to/GTFS_Irish_Fares.zip
```

In your copy of the Irish configuration, set `timetable.datasets.ie.path` to the generated ZIP and run the timetable import. Regenerate the ZIP when the source timetable changes. Open a result in **Connections** to see a ticket beside its first leg. Expand the fare for rider categories and payment options. Later legs covered by that ticket say **Included in ticket**. API clients can request fares with `withFares=true` on `/api/v6/plan`.

The generator covers verified Dublin city bus and Luas routes, eligible rail trips within Dublin Zone 1, Cork city bus routes and selected Bus Éireann town networks. It dates each fare by boarding day. Dublin and town prices run through 31 December 2026, and the published Cork rates also apply in 2027. Prices describe tickets available for the journey. Short fares, existing tickets and caps can reduce the amount charged to a Leap card. [TFI Leap fares](https://about.leapcard.ie/tfi-90-minute-fare) · [Town bus fares](https://www.transportforireland.ie/fares/bus-fares/) · [NTA fare determination](https://www.nationaltransport.ie/publications/nta-fares-determination-2026/)
