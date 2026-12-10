"""Add locally derived Irish fare products to an NTA all-operators GTFS ZIP."""

import argparse
import csv
import io
import shutil
import sys
import tempfile
from collections import Counter
from datetime import date
from pathlib import Path
from zipfile import ZIP_DEFLATED, BadZipFile, ZipFile

from irish_fare_coverage import fare_network
from irish_fare_rail import zone_one_rail_route, zone_one_rail_stop
from irish_fare_towns import is_flat_fare_town_route

SERVICE = "local_ie_fares_2026"
CORK_2027 = "local_ie_cork_2027"
# The NTA's 2026 determination explicitly retains Cork's city fares in 2027.
# Dublin and town prices change, but the precise start date is unconfirmed.
PERIODS = {
    SERVICE: (date(2026, 7, 20), date(2026, 12, 31)),
    CORK_2027: (date(2027, 1, 1), date(2027, 12, 31)),
}
ZONE = "dublin_rail_zone_1"
RIDER_INFO = "https://about.leapcard.ie/tfi-90-minute-fare"
CHILD_INFO = (
    "https://about.leapcard.ie/about/tfi-leap-card-types/child-5-8-tfi-leap-card"
)
DUBLIN_BUS_FARES = "https://www.transportforireland.ie/fares/bus-fares/"
AGENCY_FARE_URLS = {
    "1": DUBLIN_BUS_FARES,
    "3": DUBLIN_BUS_FARES,
    "03C": "https://www.transportforireland.ie/fares/new-fare-zones/",
    "2": "https://www.buseireann.ie/fare-finder",
    "WFRD": "https://www.buseireann.ie/fare-finder",
    "IR": "https://www.irishrail.ie/en-ie/rail-fares-and-tickets/fares-info",
    "10000": "https://www.luas.ie/fares/",
}
RIDERS = ("adult", "young_student", "paid_child")
NETWORKS = {
    "dublin": "Dublin City Bus and Luas",
    "dublin_rail": "DART and Dublin commuter rail",
    "cork": "Cork City Bus",
    "town": "Participating Bus Éireann town services",
}
# Adult, Young Adult or Student Leap, then standard Child Leap. These are
# individual ticket products. Actual deductions depend on card and tap history.
LEAP_PRODUCTS = {
    "dublin": (
        "Dublin 90 Minute (short fares or caps may cost less)",
        ("2.00", "1.00", "0.65"),
    ),
    "cork": ("Cork 90 Minute (before caps)", ("1.70", "0.85", "0.55")),
    "town": ("Town single", ("1.50", "0.75", "0.65")),
}


def read_rows(feed, name):
    with (
        feed.open(name) as stream,
        io.TextIOWrapper(stream, encoding="utf-8-sig", newline="") as text,
    ):
        return list(csv.DictReader(text))


def csv_bytes(fields, rows):
    stream = io.StringIO(newline="")
    writer = csv.writer(stream)
    writer.writerow(fields.split(","))
    writer.writerows(rows)
    return stream.getvalue().encode()


def fare_tables(feed):
    files = set(feed.namelist())
    if any(n.startswith("fare_") for n in files) or files.intersection(
        {
            "areas.txt",
            "stop_areas.txt",
            "networks.txt",
            "route_networks.txt",
            "rider_categories.txt",
            "timeframes.txt",
            "area_set_elements.txt",
        }
    ):
        raise ValueError(
            "The feed already contains fares or a fare network. Keep the publisher's data."
        )

    (info,) = read_rows(feed, "feed_info.txt")
    if info["feed_publisher_name"] != "National Transport Authority":
        raise ValueError("Expected the NTA all-operators timetable.")
    feed_start = date.fromisoformat(info["feed_start_date"])
    feed_end = date.fromisoformat(info["feed_end_date"])
    periods = {
        key: (max(feed_start, start), min(feed_end, end))
        for key, (start, end) in PERIODS.items()
        if feed_start <= end and start <= feed_end
    }
    if not periods:
        raise ValueError("The timetable does not overlap the verified fare dates.")

    routes = []
    for route in read_rows(feed, "routes.txt"):
        if route.get("network_id"):
            raise ValueError("The publisher already assigns routes to networks.")
        network = fare_network(route)
        if zone_one_rail_route(route):
            network = "dublin_rail"
        elif is_flat_fare_town_route(route):
            network = "town"
        if network and (network == "cork" or SERVICE in periods):
            routes.append((network, route["route_id"]))
    if not routes:
        raise ValueError("No verified Irish routes matched this feed.")

    calendar = read_rows(feed, "calendar.txt")
    fields = list(calendar[0])
    if any(
        row["service_id"] in periods
        for row in calendar + read_rows(feed, "calendar_dates.txt")
    ):
        raise ValueError("The fare calendar ID is already in use.")
    weekdays: dict[str, str] = dict.fromkeys(
        ["monday", "tuesday", "wednesday", "thursday", "friday", "saturday", "sunday"],
        "1",
    )
    for service_id, (start, end) in periods.items():
        calendar.append(
            weekdays
            | {
                "service_id": service_id,
                "start_date": start.strftime("%Y%m%d"),
                "end_date": end.strftime("%Y%m%d"),
            }
        )
    stations = [
        (ZONE, s["stop_id"])
        for s in read_rows(feed, "stops.txt")
        if zone_one_rail_stop(s)
    ]
    used = {network for network, _ in routes}
    if "dublin_rail" in used and not stations:
        raise ValueError("No verified Zone 1 rail stations matched this feed.")
    products = []
    rules = []
    transfers = []
    for city, (name, prices) in LEAP_PRODUCTS.items():
        if city not in used and not (city == "dublin" and "dublin_rail" in used):
            continue
        for rider, price in zip(RIDERS, prices, strict=True):
            products.append((city, name, "leap", rider, price, "EUR"))
        products.append((city, name, "leap", "child_5_8", "0.00", "EUR"))
        if city in used:
            for period in periods:
                if period == SERVICE or city == "cork":
                    rules.append((city, city, "", "", period, city, 0))
        if city == "dublin" and "dublin_rail" in used:
            rules.append((city, "dublin_rail", ZONE, ZONE, SERVICE, city, 0))
        if city in {"dublin", "cork"}:
            # First boarding to next boarding, unlimited eligible transfers.
            transfers.append((city, city, -1, 5400, 1, 0))
        if city == "town":
            products.extend(
                [
                    (
                        "town_cash",
                        "Town cash single",
                        "cash_ticket",
                        "adult",
                        "2.00",
                        "EUR",
                    ),
                    (
                        "town_cash",
                        "Town cash single",
                        "cash_ticket",
                        "cash_child",
                        "0.90",
                        "EUR",
                    ),
                ]
            )
            rules.append((city, city, "", "", SERVICE, "town_cash", 0))

    agencies = read_rows(feed, "agency.txt")
    agency_fields = list(agencies[0])
    if "agency_fare_url" not in agency_fields:
        agency_fields.append("agency_fare_url")
    for agency in agencies:
        if not agency.get("agency_fare_url"):
            agency["agency_fare_url"] = AGENCY_FARE_URLS.get(agency["agency_id"], "")
    tables = {
        "agency.txt": csv_bytes(
            ",".join(agency_fields), ([a[f] for f in agency_fields] for a in agencies)
        ),
        "calendar.txt": csv_bytes(
            ",".join(fields), ([r.get(f, "") for f in fields] for r in calendar)
        ),
        "timeframes.txt": csv_bytes(
            "timeframe_group_id,start_time,end_time,service_id",
            [(p, "", "", p) for p in periods],
        ),
        "networks.txt": csv_bytes(
            "network_id,network_name", [(n, NETWORKS[n]) for n in sorted(used)]
        ),
        "route_networks.txt": csv_bytes("network_id,route_id", routes),
        "rider_categories.txt": csv_bytes(
            "rider_category_id,rider_category_name,is_default_fare_category,eligibility_url",
            [
                ("adult", "Adult", 1, ""),
                ("young_student", "Young Adult or Student Leap", 0, RIDER_INFO),
                ("paid_child", "Standard Child Leap", 0, RIDER_INFO),
                (
                    "child_5_8",
                    "Child aged 5 to 8 with a Child 5–8 Leap Card",
                    0,
                    CHILD_INFO,
                ),
                ("cash_child", "Child aged 5 to 15", 0, ""),
            ],
        ),
        "fare_media.txt": csv_bytes(
            "fare_media_id,fare_media_name,fare_media_type",
            [("leap", "TFI Leap Card", 2), ("cash_ticket", "Paper ticket", 1)],
        ),
        "fare_products.txt": csv_bytes(
            "fare_product_id,fare_product_name,fare_media_id,rider_category_id,amount,currency",
            products,
        ),
        "fare_leg_rules.txt": csv_bytes(
            "leg_group_id,network_id,from_area_id,to_area_id,from_timeframe_group_id,fare_product_id,rule_priority",
            rules,
        ),
        "fare_transfer_rules.txt": csv_bytes(
            "from_leg_group_id,to_leg_group_id,transfer_count,duration_limit,duration_limit_type,fare_transfer_type",
            transfers,
        ),
    }
    if "dublin_rail" in used:
        tables["areas.txt"] = csv_bytes(
            "area_id,area_name", [(ZONE, "Dublin Zone 1 rail stations")]
        )
        tables["stop_areas.txt"] = csv_bytes("area_id,stop_id", stations)
    return tables, Counter(n for n, _ in routes)


def add_fares(source: Path, destination: Path):
    if destination.exists() and destination.samefile(source):
        raise ValueError(
            "Choose a separate output ZIP so the original timetable is preserved."
        )
    with ZipFile(source) as feed:
        tables, coverage = fare_tables(feed)
        with tempfile.TemporaryDirectory(dir=destination.parent) as tmp:
            output = Path(tmp) / "timetable.zip"
            with ZipFile(
                output, "w", compression=ZIP_DEFLATED, compresslevel=1
            ) as enriched:
                for entry in feed.infolist():
                    if entry.filename in tables:
                        continue
                    with (
                        feed.open(entry) as src,
                        enriched.open(entry.filename, "w") as dst,
                    ):
                        shutil.copyfileobj(src, dst, length=1024 * 1024)
                for name, data in tables.items():
                    enriched.writestr(name, data)
            output.replace(destination)
    return coverage


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("source", type=Path)
    parser.add_argument("destination", type=Path)
    args = parser.parse_args()
    try:
        for network, count in sorted(add_fares(args.source, args.destination).items()):
            print(f"{NETWORKS[network]}: {count} routes")
    except (OSError, KeyError, ValueError, BadZipFile) as exc:
        sys.exit(str(exc))
