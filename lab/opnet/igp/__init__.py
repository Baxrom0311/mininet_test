"""OPNET interior-routing-protocol port: OSPF / IS-IS / RIP / RIPng / EIGRP / IGRP.

Modules
  profiles   OPNET default timer presets as named profiles (+ FRR default, lab-fast)
  ospf_cfg   extended OSPF attributes (areas, stub/NSSA, virtual links, SPF throttle, ...)
  isis_cfg   extended IS-IS attributes
  rip_cfg    RIPv1/v2 extras and RIPng generator
  eigrp_cfg  EIGRP (FRR eigrpd) generator
  igrp       IGRP: not supported by FRR; analytic metric + labelled EIGRP emulation
  stats      OPNET-named statistics from real pcap / vtysh output
  hooks      convergence hooks (measurement itself is owned by another slice)
  api        FastAPI router and project validation
"""
