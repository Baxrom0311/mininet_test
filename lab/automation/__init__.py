"""NetLab Network Automation & Infrastructure as Code (IaC) Package.

Modules:
- pyats_exporter: Generates valid Cisco pyATS / Genie testbed YAML configuration
- ansible_exporter: Generates complete Ansible automation bundles (ZIP)
- terraform_exporter: Generates declarative HCL2 Terraform topology blueprints
- api: FastAPI automation router exposing blueprint endpoints
"""

from importlib import import_module

_EXPORTS = {
    "generate_ansible_bundle": "lab.automation.ansible_exporter",
    "generate_terraform_hcl": "lab.automation.terraform_exporter",
    "export_pyats_testbed": "lab.automation.pyats_exporter",
    "automation_router": "lab.automation.api",
}

__all__ = [
    "export_pyats_testbed",
    "generate_ansible_bundle",
    "generate_terraform_hcl",
    "automation_router",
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
