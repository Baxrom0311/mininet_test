"""NetLab Geo engine: coordinates, fiber physics, authentic blueprints, and BGP Anycast."""

from lab.geo.coordinates import (
    CITY_DATABASE,
    find_city_by_coords,
    get_city,
    list_cities,
    normalize_city_key,
    search_cities,
)
from lab.geo.physics import (
    DELAY_PER_KM_MS,
    DELAY_PER_KM_US,
    EARTH_RADIUS_KM,
    FIBER_REFRACTIVE_INDEX_N,
    ROUTING_FACTOR_DIRECT_AIR,
    ROUTING_FACTOR_SATELLITE,
    ROUTING_FACTOR_SUBMARINE,
    ROUTING_FACTOR_TERRESTRIAL,
    SPEED_OF_LIGHT_FIBER_KM_S,
    SPEED_OF_LIGHT_VACUUM_KM_S,
    assign_geo_link_params,
    calculate_fiber_distance_and_delay,
    haversine_distance,
)
from lab.geo.blueprints import (
    BLUEPRINTS,
    get_blueprint,
    get_city_ftth_gpon_blueprint,
    get_global_transcontinental_blueprint,
    get_uzbekistan_backbone_blueprint,
    list_blueprints,
)
from lab.geo.anycast import (
    AnycastEngine,
    anycast_manager,
)
from lab.geo.city_topologies import (
    build_tashkent_metro_topology,
)
from lab.geo.continental_topologies import (
    build_continental_topology,
)
from lab.geo.scale_engine import (
    Flow,
    LinkState,
    ScaleEngine,
    VirtualCLISession,
    scale_engine,
)
from lab.geo.isp_missions import (
    ALL_MISSIONS,
    BaseMission,
    get_isp_mission,
    inject_live_attack,
    list_isp_missions,
    start_isp_mission,
    verify_isp_mission,
)

__all__ = [
    "CITY_DATABASE",
    "get_city",
    "list_cities",
    "search_cities",
    "find_city_by_coords",
    "normalize_city_key",
    "haversine_distance",
    "calculate_fiber_distance_and_delay",
    "assign_geo_link_params",
    "EARTH_RADIUS_KM",
    "SPEED_OF_LIGHT_VACUUM_KM_S",
    "FIBER_REFRACTIVE_INDEX_N",
    "SPEED_OF_LIGHT_FIBER_KM_S",
    "DELAY_PER_KM_MS",
    "DELAY_PER_KM_US",
    "ROUTING_FACTOR_TERRESTRIAL",
    "ROUTING_FACTOR_SUBMARINE",
    "ROUTING_FACTOR_DIRECT_AIR",
    "ROUTING_FACTOR_SATELLITE",
    "BLUEPRINTS",
    "list_blueprints",
    "get_blueprint",
    "get_uzbekistan_backbone_blueprint",
    "get_global_transcontinental_blueprint",
    "get_city_ftth_gpon_blueprint",
    "AnycastEngine",
    "anycast_manager",
    "build_tashkent_metro_topology",
    "build_continental_topology",
    "ScaleEngine",
    "scale_engine",
    "Flow",
    "LinkState",
    "VirtualCLISession",
    "ALL_MISSIONS",
    "BaseMission",
    "list_isp_missions",
    "get_isp_mission",
    "start_isp_mission",
    "verify_isp_mission",
    "inject_live_attack",
]
