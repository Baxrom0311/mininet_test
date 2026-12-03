"""NetLab Network Automation & Infrastructure as Code (IaC) Package.

Modules:
- pyats_exporter: Generates valid Cisco pyATS / Genie testbed YAML configuration
- ansible_exporter: Generates complete Ansible automation bundles (ZIP)
- terraform_exporter: Generates declarative HCL2 Terraform topology blueprints
- api: FastAPI automation router exposing blueprint endpoints
"""

from lab.automation.ansible_exporter import generate_ansible_bundle
from lab.automation.terraform_exporter import generate_terraform_hcl
from lab.automation.pyats_exporter import export_pyats_testbed
from lab.automation.api import automation_router

__all__ = [
    "export_pyats_testbed",
    "generate_ansible_bundle",
    "generate_terraform_hcl",
    "automation_router",
]
