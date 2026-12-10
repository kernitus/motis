"""Bus Éireann routes covered by the TFI flat town fare."""

# TFI publishes the town services and the corresponding flat fare for standard
# and outer stops. Balbriggan, Drogheda and Navan also have separate commuter
# services with their own fares.
# https://www.transportforireland.ie/support/city-and-town-services/
# https://www.transportforireland.ie/fares/bus-fares/
# https://www.transportforireland.ie/plan-a-journey/network-maps/carlow-town-bus-services/
# https://www.transportforireland.ie/plan-a-journey/network-maps/navan-town-bus-services/
_TOWN_ROUTES = {
    # Athlone and Balbriggan
    "2_A1_c_a",
    "2_A2_c_a",
    "2_B1_c_a",
    # Carlow
    "2_CW1_a",
    "2_CW2_a",
    # Drogheda and Laytown
    "2_173_d",
    "2_D1_c_a",
    "2_D2_c_a",
    "2_D4_c_a",
    "2_D5_c_a",
    # Dundalk
    "2_174_c_a",
    "2_174A_c_a",
    "2_174B_c_a",
    # Navan
    "2_NV1_a",
    "2_NV2_a",
    # Sligo
    "2_S1_c_a",
    "2_S2_c_a",
    "2_S3_a",
}


def is_flat_fare_town_route(route: dict[str, str]) -> bool:
    """Check a Bus Éireann route in the NTA national GTFS timetable."""
    return (
        route.get("agency_id") == "2"
        and route.get("route_type") == "3"
        and route.get("route_id") in _TOWN_ROUTES
    )
