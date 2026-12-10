"""TFI 90-minute networks for checked routes in the NTA all-operators GTFS."""

# Dublin Bus timetables and city stop listings identify these public services.
# https://www.dublinbus.ie/timetables
# https://www.dublinbus.ie/journey-information/city-centre-stops
# X1 and X2 explicitly qualify under the Phase 6a and Leap rules. The 33X is
# described as Xpresso by Dublin Bus and eligible by TFI, so leave it unpriced.
# https://www.transportforireland.ie/wp-content/uploads/2025/01/Phase-6-E-Spine-Full-Booklet-14.1.25-B.pdf#page=2
# https://www.dublinbus.ie/getmedia/4f7cf6e3-6575-4996-a0ee-709ee6782b93/Route-33x.pdf
# https://about.leapcard.ie/tfi-90-minute-fare
_DUBLIN_BUS = frozenset(
    [
        "1",
        "4",
        "6",
        "7",
        "7A",
        "7B",
        "7D",
        "7E",
        "11",
        "11B",
        "13",
        "14",
        "15",
        "15A",
        "15B",
        "15D",
        "16",
        "19",
        "23",
        "24",
        "27",
        "27A",
        "27B",
        "33",
        "37",
        "38",
        "38A",
        "38B",
        "38D",
        "39",
        "39A",
        "40D",
        "40E",
        "41",
        "41B",
        "41C",
        "41D",
        "42",
        "43",
        "44",
        "44B",
        "44D",
        "47",
        "52",
        "53",
        "56A",
        "60",
        "65",
        "65A",
        "65B",
        "68",
        "68A",
        "69",
        "70",
        "74",
        "77A",
        "80",
        "82",
        "99",
        "116",
        "118",
        "120",
        "122",
        "130",
        "150",
        "151",
        "C1",
        "C2",
        "C3",
        "C4",
        "C5",
        "C6",
        "E1",
        "E2",
        "F1",
        "F2",
        "F3",
        "G1",
        "G2",
        "H1",
        "H2",
        "H3",
        "L12",
        "L14",
        "L25",
        "L53",
        "L54",
        "L58",
        "L59",
        "L89",
        "N4",
        "P29",
        "S2",
        "X1",
        "X2",
    ]
)

# Go-Ahead publishes the Dublin City and commuter services separately in its
# timetable listings. TFI also explicitly confirms the 197 fare.
# https://www.goaheadireland.ie/services
# https://www.transportforireland.ie/fares/bus-fares/
# https://www.transportforireland.ie/getting-around/by-bus/phase-5a-w-orbital/
# https://www.transportforireland.ie/getting-around/by-bus/phase-7-f-spine/
_GO_AHEAD_DUBLIN = frozenset(
    [
        "33A",
        "33B",
        "45A",
        "45B",
        "59",
        "73",
        "102",
        "104",
        "111",
        "114",
        "161",
        "197",
        "220",
        "220A",
        "236",
        "236A",
        "238",
        "270",
        "L1",
        "L2",
        "L3",
        "L15",
        "L26",
        "L27",
        "L51",
        "L52",
        "L55",
        "N2",
        "N6",
        "S4",
        "S6",
        "S8",
        "W2",
        "W4",
        "W6",
    ]
)

# NTA's fare determination gives the eligible Cork PSO routes in Table A-2.
# https://www.nationaltransport.ie/wp-content/uploads/2025/07/2025-Fares-determination-Cork-and-DCOM-Child.pdf#page=12
_CORK_CITY = frozenset(
    [
        "31",
        "201",
        "202",
        "202A",
        "203",
        "205",
        "206",
        "207",
        "207A",
        "208",
        "209",
        "209A",
        "212",
        "213",
        "214",
        "215",
        "215A",
        "216",
        "219",
        "220",
        "220A",
        "220X",
        "223",
        "223X",
        "225",
        "225L",
    ]
)

_BUS_NETWORKS = {
    "1": ("dublin", _DUBLIN_BUS),
    "3": ("dublin", _GO_AHEAD_DUBLIN),
    "2": ("cork", _CORK_CITY),
}


def fare_network(route: dict[str, str]) -> str | None:
    """Return a verified fare network for a route in the NTA GTFS."""
    agency = route.get("agency_id", "")
    short_name = route.get("route_short_name", "").strip().upper()
    route_type = route.get("route_type")
    if route_type == "0" and agency == "10000" and short_name in {"RED", "GREEN"}:
        return "dublin"
    if route_type == "3" and agency in _BUS_NETWORKS:
        network, routes = _BUS_NETWORKS[agency]
        if short_name in routes:
            return network
    # Rail requires a station-level rule because the DART route includes Zone 2.
    return None
