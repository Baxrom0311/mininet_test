"""Read-only REST endpoints (stateless analytic/catalog queries) under /api/opnet/l2wan."""
from fastapi import APIRouter, HTTPException, Query

from . import catalog, emulation, ethernet, framing, wireless

l2wan_router = APIRouter(prefix="/api/opnet/l2wan", tags=["opnet-l2-wan-wireless"])


def _guard(fn, *a, **kw):
    try:
        return fn(*a, **kw)
    except ValueError as e:
        raise HTTPException(status_code=400, detail=str(e)) from None


@l2wan_router.get("/link-types")
def link_types():
    return {"link_types": catalog.list_link_types(), "framings": framing.FRAMINGS}


@l2wan_router.get("/link-types/{name}")
def link_type(name: str, distance_km: float = Query(0.0, ge=0, le=100000), mtu: int = Query(1500, ge=64, le=9216),
              framing_overhead: bool = True, dev: str = "eth0"):
    r = _guard(emulation.resolve, name, distance_km=distance_km, mtu=mtu, framing_overhead=framing_overhead)
    r["tc"] = _guard(emulation.netem_command, dev, name, distance_km=distance_km, mtu=mtu)
    return r


@l2wan_router.get("/ethernet/csma-cd")
def csma_cd(rate_bps: float = Query(10e6, gt=0), n_stations: int = Query(2, ge=1, le=1024),
            frame_bytes: int = Query(1500, ge=46, le=9000), duplex: str = Query("half", pattern="^(half|full)$")):
    return _guard(ethernet.csma_cd, rate_bps, n_stations, frame_bytes, duplex)


@l2wan_router.get("/wlan/dcf")
def wlan_dcf(n_stations: int = Query(1, ge=1, le=200), phy_mbps: float = Query(54.0, gt=0, le=10000),
             payload_bytes: int = Query(1500, ge=1, le=2304), standard: str = "80211g"):
    return _guard(wireless.wlan_dcf, n_stations, phy_mbps, payload_bytes, standard)


@l2wan_router.get("/satellite")
def satellite(orbit: str = "GEO", elevation_deg: float = Query(90.0, ge=5, le=90)):
    return _guard(wireless.satellite_link, orbit, elevation_deg)


@l2wan_router.get("/mobile-ip")
def mobile_ip(rtt_mn_fa_ms: float = Query(10.0, ge=0), rtt_fa_ha_ms: float = Query(50.0, ge=0),
              adv_interval_s: float = Query(1.0, ge=0), l2_handoff_ms: float = Query(50.0, ge=0)):
    return _guard(wireless.mobile_ip, rtt_mn_fa_ms=rtt_mn_fa_ms, rtt_fa_ha_ms=rtt_fa_ha_ms,
                  adv_interval_s=adv_interval_s, l2_handoff_ms=l2_handoff_ms)


@l2wan_router.get("/manet")
def manet():
    return wireless.manet_daemons()
