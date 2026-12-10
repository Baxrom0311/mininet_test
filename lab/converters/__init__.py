"""NetLab topology converters package (Containerlab, GraphML, Graphviz DOT, Cisco Packet Tracer, CML/GNS3)."""

from importlib import import_module

_EXPORTS = {
    "parse_cisco_pkt": "lab.converters.cisco_pkt",
    "export_cisco_pkt": "lab.converters.cisco_pkt",
    "import_containerlab": "lab.converters.containerlab",
    "export_containerlab": "lab.converters.containerlab",
    "import_graphviz_dot": "lab.converters.dot",
    "export_graphviz_dot": "lab.converters.dot",
    "parse_cml_yaml": "lab.converters.gns3_cml",
    "export_cml_yaml": "lab.converters.gns3_cml",
    "import_graphml": "lab.converters.graphml",
    "export_graphml": "lab.converters.graphml",
}

__all__ = [
    "export_containerlab",
    "import_containerlab",
    "export_graphml",
    "import_graphml",
    "export_graphviz_dot",
    "import_graphviz_dot",
    "parse_cisco_pkt",
    "export_cisco_pkt",
    "parse_cml_yaml",
    "export_cml_yaml",
]


def __getattr__(name: str):
    module_path = _EXPORTS.get(name)
    if module_path is not None:
        value = getattr(import_module(module_path), name)
        globals()[name] = value
        return value
    raise AttributeError(f"module {__name__!r} has no attribute {name!r}")


def __dir__():
    return sorted(set(globals()) | set(__all__))
