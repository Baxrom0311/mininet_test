"""Named, reusable failure schedules (OPNET Failure/Recovery objects referenced by many scenarios).

Project level:

    "failure_schedules": {
      "core-cut": {"objects": [{"link": "l4", "fail_t": 10, "recover_t": 16},
                               {"device": "r2", "fail_t": 20}],          # no recover_t: stays down
                   "events": [{"t": 3, "action": "link_down", "link": "l1"}],   # raw events, optional
                   "failures": {"seed": 1, "links": {"mtbf_s": 300, "mttr_s": 30}}}   # MTBF/MTTR, optional
    }

Scenario level (inline form keeps working):  "failure_schedule": "core-cut"   (or a list of names)
or `"failures": {"ref": "core-cut"}`.

resolve(project, sc) -> a scenario copy where every referenced schedule is expanded into ordinary
link_down/link_up `events` (source "schedule", cause [name]) and `failures` holds the MTBF/MTTR spec.
Two scenarios referencing one schedule therefore expand to identical events. A device object fails
all of its cables. Unknown names / bad targets raise ValueError (reported as input errors).
Overlapping fail windows of different objects on the same link are NOT merged (use `failures`
if union semantics are needed).
"""

import copy

REF_KEYS = ("failure_schedule", "failure_schedules")


def _names(sc):
    names = []
    for key in REF_KEYS:
        v = sc.get(key)
        if isinstance(v, str):
            names.append(v)
        elif isinstance(v, list):
            names.extend(v)
        elif v is not None:
            raise ValueError(f"{key}: name or list of names required")
    f = sc.get("failures")
    if isinstance(f, dict) and "ref" in f:
        names.append(f["ref"])
    return names


def uses_schedule(sc):
    return isinstance(sc, dict) and bool(sc.get("failure_schedule") or sc.get("failure_schedules")
                                         or (isinstance(sc.get("failures"), dict) and "ref" in sc["failures"]))


def _links_of(project, target):
    links = project.get("links") or {}
    if "link" in target:
        if target["link"] not in links:
            raise ValueError(f"failure schedule: link {target['link']!r} not in project")
        return [target["link"]]
    dev = target.get("device")
    if dev not in (project.get("devices") or {}):
        raise ValueError(f"failure schedule: device {dev!r} not in project")
    return sorted(lid for lid, l in links.items()
                  if dev in ((l.get("a") or {}).get("dev"), (l.get("b") or {}).get("dev")))


def schedule_events(project, name):
    sched = (project.get("failure_schedules") or {}).get(name)
    if not isinstance(sched, dict):
        raise ValueError(f"failure schedule {name!r} is not defined in project.failure_schedules")
    events = []
    for i, o in enumerate(sched.get("objects") or []):
        if not isinstance(o, dict) or not (("link" in o) ^ ("device" in o)):
            raise ValueError(f"failure schedule {name!r}.objects[{i}]: exactly one of link/device required")
        if not isinstance(o.get("fail_t"), (int, float)) or o["fail_t"] < 0:
            raise ValueError(f"failure schedule {name!r}.objects[{i}].fail_t: number >= 0 required")
        rec = o.get("recover_t")
        if rec is not None and (not isinstance(rec, (int, float)) or rec <= o["fail_t"]):
            raise ValueError(f"failure schedule {name!r}.objects[{i}].recover_t must be > fail_t")
        for lid in _links_of(project, o):
            events.append({"t": o["fail_t"], "action": "link_down", "link": lid, "source": "schedule", "cause": [name]})
            if rec is not None:
                events.append({"t": rec, "action": "link_up", "link": lid, "source": "schedule", "cause": [name]})
    for i, e in enumerate(sched.get("events") or []):
        if not isinstance(e, dict) or e.get("action") not in ("link_down", "link_up") or e.get("link") not in (project.get("links") or {}):
            raise ValueError(f"failure schedule {name!r}.events[{i}]: link_down/link_up on an existing link required")
        events.append({**e, "source": "schedule", "cause": [name]})
    return events


def resolve(project, sc):
    """Return `sc` unchanged when it references no schedule, else an expanded copy."""
    if not uses_schedule(sc):
        return sc
    out = copy.deepcopy(sc)
    events = list(out.get("events") or [])
    failures = out.get("failures") if isinstance(out.get("failures"), dict) and "ref" not in out["failures"] else None
    for name in _names(sc):
        events.extend(schedule_events(project, name))
        spec = ((project.get("failure_schedules") or {}).get(name) or {}).get("failures")
        if spec:
            if failures is not None and failures != spec:
                raise ValueError("failure schedule: scenario already has a different `failures` spec")
            failures = copy.deepcopy(spec)
    for key in REF_KEYS:
        out.pop(key, None)
    out.pop("failures", None)
    if failures:
        out["failures"] = failures
    out["events"] = sorted(events, key=lambda e: (float(e.get("t", 0)), 0 if e.get("action") == "link_up" else 1))
    return out
