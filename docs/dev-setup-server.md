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

The standalone example uses the three NTA feeds. To use TII forecasts for Luas and Irish Rail train positions, follow the [operator protocol settings](setup.md#real-time-protocols) before importing. Set the NTA TripUpdates protocol to `nta`, add `luas` and `irishrail` on the same dataset and keep vehicle positions and alerts on `gtfsrt`. Include the operators' required attribution on the service's data sources page.

The example attaches NTA trip updates, vehicle positions and service alerts to the same Irish timetable. MOTIS requests the feeds from the NTA directly. It fetches vehicle positions every 25 seconds with one token, and trip updates every 50 seconds and alerts every five minutes with the other. The NTA's gateway refuses a fourth request on one token within 60 seconds, although its written policy states one request every 60 seconds. These intervals keep each token to at most three requests in any 60 seconds. [Irish configuration](examples/ireland.yml) · [Per-feed update intervals](setup.md#per-feed-update-intervals) · [NTA fair usage policy](https://developer.nationaltransport.ie/usagepolicy)

Copy the example to a location outside the repository and replace `FIRST_NTA_TOKEN` and `SECOND_NTA_TOKEN` with the pair of tokens from the NTA developer portal. Keep that copy private. Run one MOTIS instance at a time with these tokens, because every instance counts against the same limit.

To save the feeds for a replay, create a `dump_rt` directory in the directory where you start the server. MOTIS then writes each response it fetches to that directory. Starting the server with `timetable.canned_rt: true` applies the saved files and requests nothing.

Place the Irish map extract (`region.osm.pbf`), the NTA timetable (`GTFS_All.zip`) and the MOTIS `tiles-profiles` directory in the import directory. Run the following commands there with `motis` on your path. [NTA timetable](https://www.transportforireland.ie/transitData/Data/GTFS_All.zip)

```sh
motis import -c /path/to/your/ireland.yml
motis server
```

Open the dev UI at [localhost:5173](http://localhost:5173/?motis=18765). The information icon beside an affected departure opens the notice. Journey details also show alerts for the selected service and stops.

### Irish bike share

The example also loads four bike share feeds, none of which needs a key: Dublinbikes, Bleeper and Moby in Dublin, and Beryl in Belfast. MOTIS fetches them when the server starts, so adding or removing a feed needs a restart and no import. The planner offers the bikes through the `RENTAL` mode and shows stations, free bikes and zones on the map. Dublin City Council lists the three Dublin feeds under CC BY 4.0, JCDecaux asks for a credit with the date of the data, and Beryl publishes under CDLA-Permissive-2.0. [GBFS configuration](setup.md#gbfs-configuration) · [Dublinbikes](https://data.gov.ie/dataset/dublinbikes-api) · [Bleeper](https://data.gov.ie/dataset/bleeperbike) · [Moby](https://data.gov.ie/dataset/moby-bikes) · [JCDecaux open licence](https://developer.jcdecaux.com/#/opendata/license)

### Irish journey fares

To add fares, generate a separate timetable ZIP from the NTA national timetable. Run this from the MOTIS repository with Python 3.11 or later. [NTA timetable and attribution](https://data.gov.ie/en_GB/dataset/nta-gtfs)

```sh
python3 tools/irish_fares.py /path/to/GTFS_All.zip /path/to/GTFS_Irish_Fares.zip
```

In your copy of the Irish configuration, set `timetable.datasets.ie.path` to the generated ZIP and run the timetable import. Regenerate the ZIP when the source timetable changes. Open a result in **Connections** to see a ticket beside its first leg. Expand the fare for rider categories and payment options. Later legs covered by that ticket say **Included in ticket**. API clients can request fares with `withFares=true` on `/api/v6/plan`.

The generator covers verified Dublin city bus and Luas routes, eligible rail trips within Dublin Zone 1, Cork city bus routes and selected Bus Éireann town networks. It dates each fare by boarding day. Dublin and town prices run through 31 December 2026, and the published Cork rates also apply in 2027. Prices describe tickets available for the journey. Short fares, existing tickets and caps can reduce the amount charged to a Leap card. [TFI Leap fares](https://about.leapcard.ie/tfi-90-minute-fare) · [Town bus fares](https://www.transportforireland.ie/fares/bus-fares/) · [NTA fare determination](https://www.nationaltransport.ie/publications/nta-fares-determination-2026/)
