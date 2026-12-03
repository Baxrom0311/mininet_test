"""Ansible Playbook and Role bundle exporter for NetLab topologies.

Generates a ready-to-run ZIP archive containing:
- inventory.ini (categorized by routers, switches, hosts, servers)
- group_vars/ (all.yml, routers.yml, switches.yml, hosts.yml)
- host_vars/<dev>.yml (per-device interface, routing, IP, and FRR settings)
- site.yml (root deployment playbook)
- roles/interfaces (L2/L3 interface provisioning tasks, jinja2 templates, handlers)
- roles/frr (FRRouting zebra, ospfd, bgpd configuration, templates, daemons, handlers)
"""

from __future__ import annotations

import io
import ipaddress
from typing import Any, Dict, List, Optional


def _dump_yaml(data: Any, indent: int = 0) -> str:
    """Serializes data to YAML format, using PyYAML if available or fallback."""
    try:
        import yaml
    except ImportError:
        yaml = None
    if yaml is not None:
        return yaml.dump(data, sort_keys=False)
    lines: List[str] = []
    prefix = "  " * indent
    if isinstance(data, dict):
        for k, v in data.items():
            if isinstance(v, (dict, list)):
                lines.append(f"{prefix}{k}:")
                lines.append(_dump_yaml(v, indent + 1))
            else:
                val_str = "true" if v is True else "false" if v is False else str(v)
                lines.append(f"{prefix}{k}: {val_str}")
    elif isinstance(data, list):
        for item in data:
            if isinstance(item, (dict, list)):
                lines.append(f"{prefix}-")
                lines.append(_dump_yaml(item, indent + 1))
            else:
                val_str = "true" if item is True else "false" if item is False else str(item)
                lines.append(f"{prefix}- {val_str}")
    else:
        lines.append(f"{prefix}{data}")
    return "\n".join(lines)


def _safe_str(val: Any) -> str:
    return str(val) if val is not None else ""


def generate_ansible_bundle(project: Optional[Dict[str, Any]] = None) -> bytes:
    """Generates a complete Ansible configuration ZIP bundle from a NetLab project."""
    import zipfile

    proj = project or {}
    proj_name = proj.get("name", "netlab_topology")
    devices = proj.get("devices") or {}
    proj.get("links") or {}

    buf = io.BytesIO()
    with zipfile.ZipFile(buf, "w", zipfile.ZIP_DEFLATED) as zf:
        # 1. ansible.cfg
        ansible_cfg = (
            "[defaults]\n"
            "inventory = inventory.ini\n"
            "host_key_checking = False\n"
            "retry_files_enabled = False\n"
            "stdout_callback = yaml\n"
            "bin_ansible_callbacks = True\n"
            "forks = 20\n"
            "timeout = 30\n"
            "\n"
            "[privilege_escalation]\n"
            "become = True\n"
            "become_method = sudo\n"
            "become_user = root\n"
            "become_ask_pass = False\n"
            "\n"
            "[ssh_connection]\n"
            "ssh_args = -o ControlMaster=auto -o ControlPersist=60s -o StrictHostKeyChecking=no -o UserKnownHostsFile=/dev/null\n"
            "pipelining = True\n"
        )
        zf.writestr("ansible.cfg", ansible_cfg)

        # 2. Inventory.ini
        routers: List[str] = []
        switches: List[str] = []
        hosts: List[str] = []

        # Map to find first interface IP for management connection
        dev_mgmt_ips: Dict[str, str] = {}
        for dname, dev in sorted(devices.items()):
            dtype = dev.get("type", "host")
            cfg = dev.get("config") or {}
            ifaces = cfg.get("interfaces") or {}

            mgmt_ip = "127.0.0.1"
            for ifn, ifcfg in ifaces.items():
                raw_ip = ifcfg.get("ip") if isinstance(ifcfg, dict) else str(ifcfg)
                if raw_ip and "/" in raw_ip:
                    try:
                        mgmt_ip = str(ipaddress.ip_interface(raw_ip).ip)
                        break
                    except Exception:
                        pass
                elif raw_ip:
                    mgmt_ip = raw_ip
                    break
            dev_mgmt_ips[dname] = mgmt_ip

            if dtype == "router":
                routers.append(f"{dname} ansible_host={mgmt_ip}")
            elif dtype in ("switch", "p4switch", "wifiap"):
                switches.append(f"{dname}")
            else:
                hosts.append(f"{dname} ansible_host={mgmt_ip}")

        inv_lines = [
            f"# NetLab Topology Inventory - {proj_name}",
            "",
            "[routers]",
        ]
        inv_lines.extend(routers or ["# (no routers)"])
        inv_lines.append("")
        inv_lines.append("[switches]")
        inv_lines.extend(switches or ["# (no switches)"])
        inv_lines.append("")
        inv_lines.append("[hosts]")
        inv_lines.extend(hosts or ["# (no hosts)"])
        inv_lines.append("")
        inv_lines.extend([
            "[all:vars]",
            "ansible_connection=ssh",
            "ansible_user=netlab",
            "ansible_python_interpreter=/usr/bin/python3",
            "netlab_project=" + proj_name,
            "",
        ])
        zf.writestr("inventory.ini", "\n".join(inv_lines))

        # 3. group_vars/
        group_all = {
            "project_name": proj_name,
            "dns_servers": ["8.8.8.8", "1.1.1.1"],
            "domain_name": f"{proj_name}.local",
            "ntp_servers": ["pool.ntp.org"],
            "network_domain": "lab.internal",
        }
        zf.writestr("group_vars/all.yml", _dump_yaml(group_all))

        group_routers = {
            "ip_forwarding": True,
            "frr_enabled": True,
            "frr_daemons": ["zebra", "ospfd", "bgpd", "staticd"],
            "sysctl_settings": {
                "net.ipv4.ip_forward": 1,
                "net.ipv6.conf.all.forwarding": 1,
                "net.ipv4.conf.all.rp_filter": 0,
            },
        }
        zf.writestr("group_vars/routers.yml", _dump_yaml(group_routers))

        group_switches = {
            "switch_mode": "standalone",
            "stp_enabled": False,
            "igmp_snooping": True,
        }
        zf.writestr("group_vars/switches.yml", _dump_yaml(group_switches))

        group_hosts = {
            "ip_forwarding": False,
            "enable_dhcp_client": False,
        }
        zf.writestr("group_vars/hosts.yml", _dump_yaml(group_hosts))

        # 4. host_vars/
        for dname, dev in devices.items():
            dtype = dev.get("type", "host")
            cfg = dev.get("config") or {}
            ifaces = cfg.get("interfaces") or {}

            parsed_ifaces: List[Dict[str, Any]] = []
            for ifn, ifcfg in sorted(ifaces.items()):
                raw_ip = ifcfg.get("ip") if isinstance(ifcfg, dict) else str(ifcfg)
                if_dict: Dict[str, Any] = {"name": ifn, "raw_ip": raw_ip}
                if raw_ip and "/" in raw_ip:
                    try:
                        if_obj = ipaddress.ip_interface(raw_ip)
                        if_dict["ip"] = str(if_obj.ip)
                        if_dict["netmask"] = str(if_obj.netmask)
                        if_dict["prefix"] = if_obj.network.prefixlen
                        if_dict["network"] = str(if_obj.network.network_address)
                        if_dict["broadcast"] = str(if_obj.network.broadcast_address)
                    except Exception:
                        if_dict["ip"] = raw_ip
                else:
                    if_dict["ip"] = raw_ip or ""

                if isinstance(ifcfg, dict) and "mac" in ifcfg:
                    if_dict["mac"] = ifcfg["mac"]
                parsed_ifaces.append(if_dict)

            hvar: Dict[str, Any] = {
                "hostname": dname,
                "device_id": dev.get("id", 0),
                "device_type": dtype,
                "management_ip": dev_mgmt_ips.get(dname, "127.0.0.1"),
                "interfaces": parsed_ifaces,
            }

            if cfg.get("gateway"):
                hvar["gateway"] = cfg["gateway"]

            if dtype == "router":
                daemons = cfg.get("daemons") or ["zebra", "ospfd"]
                if "zebra" not in daemons:
                    daemons = ["zebra"] + daemons
                hvar["frr"] = {
                    "daemons": daemons,
                    "startup_config": cfg.get("startup", ""),
                }
                if cfg.get("bgp"):
                    hvar["frr"]["bgp"] = cfg["bgp"]

            zf.writestr(f"host_vars/{dname}.yml", _dump_yaml(hvar))

        # 5. site.yml
        site_yml = (
            "---\n"
            "- name: Apply Network Interfaces Configuration\n"
            "  hosts: all\n"
            "  become: true\n"
            "  roles:\n"
            "    - interfaces\n"
            "\n"
            "- name: Provision FRRouting Daemons and Routing Protocols\n"
            "  hosts: routers\n"
            "  become: true\n"
            "  roles:\n"
            "    - frr\n"
        )
        zf.writestr("site.yml", site_yml)

        # 6. roles/interfaces/
        interfaces_tasks = (
            "---\n"
            "- name: Ensure essential networking utilities are installed\n"
            "  apt:\n"
            "    name:\n"
            "      - iproute2\n"
            "      - ifupdown\n"
            "      - net-tools\n"
            "      - ethtool\n"
            "    state: present\n"
            "    update_cache: yes\n"
            "  when: ansible_os_family == 'Debian'\n"
            "\n"
            "- name: Configure /etc/network/interfaces\n"
            "  template:\n"
            "    src: interfaces.j2\n"
            "    dest: /etc/network/interfaces\n"
            "    mode: '0644'\n"
            "  notify: Restart Networking\n"
            "\n"
            "- name: Enable IPv4 forwarding on routers\n"
            "  sysctl:\n"
            "    name: net.ipv4.ip_forward\n"
            "    value: '1'\n"
            "    state: present\n"
            "    reload: yes\n"
            "  when: device_type == 'router'\n"
        )
        zf.writestr("roles/interfaces/tasks/main.yml", interfaces_tasks)

        interfaces_j2 = (
            "# Generated by NetLab Automation Exporter for {{ hostname }}\n"
            "auto lo\n"
            "iface lo inet loopback\n"
            "\n"
            "{% for iface in interfaces %}\n"
            "auto {{ iface.name }}\n"
            "{% if iface.ip %}\n"
            "iface {{ iface.name }} inet static\n"
            "    address {{ iface.ip }}\n"
            "    netmask {{ iface.netmask | default('255.255.255.0') }}\n"
            "{% if gateway is defined and loop.first %}\n"
            "    gateway {{ gateway }}\n"
            "{% endif %}\n"
            "{% else %}\n"
            "iface {{ iface.name }} inet manual\n"
            "{% endif %}\n"
            "\n"
            "{% endfor %}\n"
        )
        zf.writestr("roles/interfaces/templates/interfaces.j2", interfaces_j2)

        interfaces_handlers = (
            "---\n"
            "- name: Restart Networking\n"
            "  service:\n"
            "    name: networking\n"
            "    state: restarted\n"
        )
        zf.writestr("roles/interfaces/handlers/main.yml", interfaces_handlers)

        # 7. roles/frr/
        frr_tasks = (
            "---\n"
            "- name: Ensure FRRouting packages are installed\n"
            "  apt:\n"
            "    name:\n"
            "      - frr\n"
            "      - frr-pythontools\n"
            "    state: present\n"
            "    update_cache: yes\n"
            "  when: ansible_os_family == 'Debian'\n"
            "\n"
            "- name: Enable requested FRR daemons\n"
            "  template:\n"
            "    src: daemons.j2\n"
            "    dest: /etc/frr/daemons\n"
            "    owner: frr\n"
            "    group: frr\n"
            "    mode: '0640'\n"
            "  notify: Restart FRR\n"
            "\n"
            "- name: Deploy FRR unified configuration\n"
            "  template:\n"
            "    src: frr.conf.j2\n"
            "    dest: /etc/frr/frr.conf\n"
            "    owner: frr\n"
            "    group: frr\n"
            "    mode: '0640'\n"
            "  notify: Reload FRR\n"
            "\n"
            "- name: Deploy VTYSH configuration\n"
            "  template:\n"
            "    src: vtysh.conf.j2\n"
            "    dest: /etc/frr/vtysh.conf\n"
            "    owner: frr\n"
            "    group: frr\n"
            "    mode: '0640'\n"
            "\n"
            "- name: Ensure FRR service is active and enabled on boot\n"
            "  service:\n"
            "    name: frr\n"
            "    state: started\n"
            "    enabled: yes\n"
        )
        zf.writestr("roles/frr/tasks/main.yml", frr_tasks)

        frr_daemons_j2 = (
            "# FRR daemons configuration for {{ hostname }}\n"
            "zebra=yes\n"
            "bgpd={% if 'bgpd' in frr.daemons %}yes{% else %}no{% endif %}\n"
            "ospfd={% if 'ospfd' in frr.daemons %}yes{% else %}no{% endif %}\n"
            "ospf6d={% if 'ospf6d' in frr.daemons %}yes{% else %}no{% endif %}\n"
            "ripd={% if 'ripd' in frr.daemons %}yes{% else %}no{% endif %}\n"
            "ripngd=no\n"
            "isisd={% if 'isisd' in frr.daemons %}yes{% else %}no{% endif %}\n"
            "pimd={% if 'pimd' in frr.daemons %}yes{% else %}no{% endif %}\n"
            "ldpd={% if 'ldpd' in frr.daemons %}yes{% else %}no{% endif %}\n"
            "nhrpd=no\n"
            "eigrpd={% if 'eigrpd' in frr.daemons %}yes{% else %}no{% endif %}\n"
            "babeld=no\n"
            "sharpd=no\n"
            "pbrd=no\n"
            "bfdd={% if 'bfdd' in frr.daemons %}yes{% else %}no{% endif %}\n"
            "fabricd=no\n"
            "vrrpd={% if 'vrrpd' in frr.daemons %}yes{% else %}no{% endif %}\n"
            "\n"
            "vtysh_enable=yes\n"
            "zebra_options=\"  -A 127.0.0.1 -s 90000000\"\n"
            "bgpd_options=\"   -A 127.0.0.1\"\n"
            "ospfd_options=\"  -A 127.0.0.1\"\n"
            "isisd_options=\"  -A 127.0.0.1\"\n"
        )
        zf.writestr("roles/frr/templates/daemons.j2", frr_daemons_j2)

        frr_conf_j2 = (
            "{% if frr.startup_config %}\n"
            "{{ frr.startup_config }}\n"
            "{% else %}\n"
            "frr version 8.4\n"
            "frr defaults traditional\n"
            "hostname {{ hostname }}\n"
            "log syslog informational\n"
            "no ipv6 forwarding\n"
            "service integrated-vtysh-config\n"
            "!\n"
            "{% for iface in interfaces %}\n"
            "interface {{ iface.name }}\n"
            "{% if iface.ip %}\n"
            " ip address {{ iface.ip }}/{{ iface.prefix | default(24) }}\n"
            "{% endif %}\n"
            "!\n"
            "{% endfor %}\n"
            "{% if frr.bgp is defined %}\n"
            "router bgp {{ frr.bgp.asn }}\n"
            "{% if frr.bgp.router_id is defined %}\n"
            " bgp router-id {{ frr.bgp.router_id }}\n"
            "{% endif %}\n"
            "{% for nb in frr.bgp.neighbors | default([]) %}\n"
            " neighbor {{ nb.ip }} remote-as {{ nb.remote_as }}\n"
            "{% if nb.next_hop_self | default(false) %}\n"
            " neighbor {{ nb.ip }} next-hop-self\n"
            "{% endif %}\n"
            "{% endfor %}\n"
            "{% for net in frr.bgp.networks | default([]) %}\n"
            " network {{ net }}\n"
            "{% endfor %}\n"
            "!\n"
            "{% endif %}\n"
            "line vty\n"
            "!\n"
            "{% endif %}\n"
        )
        zf.writestr("roles/frr/templates/frr.conf.j2", frr_conf_j2)

        vtysh_conf_j2 = (
            "service integrated-vtysh-config\n"
            "hostname {{ hostname }}\n"
        )
        zf.writestr("roles/frr/templates/vtysh.conf.j2", vtysh_conf_j2)

        frr_handlers = (
            "---\n"
            "- name: Restart FRR\n"
            "  service:\n"
            "    name: frr\n"
            "    state: restarted\n"
            "\n"
            "- name: Reload FRR\n"
            "  service:\n"
            "    name: frr\n"
            "    state: reloaded\n"
        )
        zf.writestr("roles/frr/handlers/main.yml", frr_handlers)

    return buf.getvalue()
