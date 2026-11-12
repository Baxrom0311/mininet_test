"""NetLab Network Automation & Infrastructure as Code (IaC) Package.

Modules:
- ansible_exporter: Generates complete Ansible automation bundles (ZIP)
- terraform_exporter: Generates declarative HCL2 Terraform topology blueprints
"""

from lab.automation.ansible_exporter import generate_ansible_bundle
from lab.automation.terraform_exporter import generate_terraform_hcl

__all__ = [
    "generate_ansible_bundle",
    "generate_terraform_hcl",
]
