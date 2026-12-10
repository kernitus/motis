"""Dublin Zone 1 rail coverage for the NTA's national GTFS timetable."""

# Iarnród Éireann lists DART and these three commuter corridors separately from
# Intercity on its timetable page. The GTFS Rosslare corridor combines intercity
# and commuter trips under the same route IDs, so it cannot use a route-level rule.
# https://www.irishrail.ie/en-ie/train-timetables/timetables-by-route
_COMMUTER_CORRIDORS = {
    "BRAY-HOWTH": "DART",
    "DUB-DRO/DUN": "rail",
    "DUB-MAYNOOTH": "rail",
    "DUB-PORTLAOIS": "Commuter",
}

# Station IDs in the CC BY 4.0 NTA timetable, matched to Irish Rail's Zone 1
# list and network maps. The maps fill the gaps in the text list. The NTA rail
# census places Kishoge between the Zone 1 stations Adamstown and Fonthill.
# https://data.gov.ie/dataset/nta-gtfs
# https://www.irishrail.ie/en-ie/rail-fares-and-tickets/fares-info/dublin-city-commuter/accessible-zone-map
# https://www.irishrail.ie/en-ie/rail-fares-and-tickets/fares-info/dublin-city-commuter/zone-map
# https://www.irishrail.ie/en-ie/travel-information/station-and-route-maps/accessible-details-dublin-area
# https://www.nationaltransport.ie/wp-content/uploads/2025/04/National-Rail-Census-Report-2024.pdf#page=8
_ZONE_ONE_STATIONS = {
    # Northern line and Howth branch
    "8240IR0130",  # Rush and Lusk
    "8240IR0016",  # Donabate
    "8240IR0020",  # Malahide
    "8240IR0138",  # Portmarnock
    "8220IR0139",  # Clongriffin
    "8240IR0017",  # Howth
    "8240IR0024",  # Sutton
    "8240IR0140",  # Bayside
    "8240IR0025",  # Howth Junction and Donaghmede
    "8220IR0141",  # Kilbarrack
    "8220IR0035",  # Raheny
    "8220IR0131",  # Harmonstown
    "8220IR3881",  # Killester
    "8220IR0032",  # Clontarf Road
    # City centre and south to Bray
    "8220IR0007",  # Connolly
    "8220IR0025",  # Tara Street
    "8220IR0134",  # Dublin Pearse
    "8220IR0135",  # Grand Canal Dock
    "8220IR0133",  # Lansdowne Road
    "8220IR0028",  # Sandymount
    "8220IR0034",  # Sydney Parade
    "8250IR0039",  # Booterstown
    "8250IR0030",  # Blackrock
    "8250IR0029",  # Seapoint
    "8250IR0042",  # Salthill and Monkstown
    "8250IR0124",  # Dún Laoghaire
    "8250IR0111",  # Sandycove and Glasthule
    "8250IR0037",  # Glenageary
    "8250IR0014",  # Dalkey
    "8250IR0021",  # Killiney
    "8250IR0022",  # Shankill
    "8220WBROK",  # Woodbrook
    "8350IR0123",  # Bray
    # Western line via Maynooth and the M3 Parkway branch
    "8260IR0058",  # Maynooth
    "8260IR0061",  # Leixlip Louisa Bridge
    "8260IR0062",  # Leixlip Confey
    "8310IR0083",  # M3 Parkway
    "8310IR0084",  # Dunboyne
    "8240IR0030",  # Hansfield
    "8240IR0041",  # Clonsilla
    "8240IR0040",  # Coolmine
    "8240IR0031",  # Castleknock
    "8240IR0015",  # Navan Road Parkway
    "8220IR0013",  # Ashtown
    "8220IR0014",  # Pelletstown
    "8220IR0026",  # Broombridge
    "8220IR0027",  # Drumcondra
    "8220IR0137",  # Docklands
    # Southwestern line to Hazelhatch and Celbridge
    "8220IR0132",  # Dublin Heuston
    "8220IR0129",  # Park West and Cherry Orchard
    "8230IR0036",  # Clondalkin Fonthill
    "8220KISHO",  # Kishoge
    "8230IR0128",  # Adamstown
    "8260IR0063",  # Hazelhatch and Celbridge
}


def zone_one_rail_route(route: dict[str, str]) -> bool:
    """Identify a verified route. Both journey endpoints must also match Zone 1."""
    corridor, _, direction = route.get("route_id", "").rpartition("-")
    return (
        route.get("agency_id") == "IR"
        and route.get("route_type") == "2"
        and direction in {"I", "O"}
        and corridor in _COMMUTER_CORRIDORS
        and route.get("route_short_name") == _COMMUTER_CORRIDORS[corridor]
    )


def zone_one_rail_stop(stop: dict[str, str]) -> bool:
    """Match station IDs and platforms belonging to those stations."""
    location_type = stop.get("location_type", "")
    return (
        location_type in {"", "0", "1"} and stop.get("stop_id") in _ZONE_ONE_STATIONS
    ) or (
        location_type in {"", "0"} and stop.get("parent_station") in _ZONE_ONE_STATIONS
    )
