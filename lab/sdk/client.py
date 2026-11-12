"""NetLab Enterprise NetDevOps Python SDK Client.

Provides a unified programmatic Python client for automating NetLab topologies,
running Cisco IOS CLI commands, streaming telemetry, exporting Cisco pyATS testbeds,
grading NetAcad labs, and converting Packet Tracer / CML topologies.
"""

from __future__ import annotations

import json
import os
from typing import Any, Dict, List, Optional, Union
from urllib.parse import quote

import httpx
from starlette.testclient import TestClient


class NetLabClient:
    """Enterprise Python SDK Client for NetLab."""

    def __init__(
        self,
        base_url: str = "http://127.0.0.1:8000",
        token: Optional[str] = None,
        app: Optional[Any] = None,
        session: Optional[Any] = None,
        timeout: float = 30.0,
    ) -> None:
        """Initializes the NetLab SDK client.

        Args:
            base_url: Base URL for NetLab REST API (e.g. 'http://127.0.0.1:8000').
            token: Optional security token for authentication.
            app: Optional FastAPI/Starlette application instance for in-process testing.
            session: Optional pre-configured HTTP client / session.
            timeout: HTTP request timeout in seconds.
        """
        self.base_url = (base_url or "http://127.0.0.1:8000").rstrip("/")
        self.token = token
        self.timeout = timeout
        self.current_project: Optional[Dict[str, Any]] = None

        if app is not None:
            self._session = TestClient(app, base_url=self.base_url)
            self._is_testclient = True
        elif session is not None:
            self._session = session
            self._is_testclient = False
        else:
            self._session = httpx.Client(base_url=self.base_url, timeout=self.timeout)
            self._is_testclient = False

        if self.token:
            if hasattr(self._session, "cookies"):
                try:
                    self._session.cookies.set("netlab_token", self.token)
                except Exception:
                    pass

    def __enter__(self) -> NetLabClient:
        return self

    def __exit__(self, exc_type: Any, exc_val: Any, exc_tb: Any) -> None:
        self.close()

    def close(self) -> None:
        """Closes the underlying HTTP session."""
        if hasattr(self._session, "close"):
            try:
                self._session.close()
            except Exception:
                pass

    def _request(self, method: str, path: str, **kwargs: Any) -> Any:
        """Internal dispatcher executing authenticated HTTP requests."""
        headers = kwargs.pop("headers", {}) or {}
        if self.token:
            headers.setdefault("X-NetLab-Token", self.token)
            headers.setdefault("Authorization", f"Bearer {self.token}")

        cookies = kwargs.pop("cookies", None)
        if cookies:
            kwargs["cookies"] = cookies

        params = kwargs.pop("params", None)
        if self.token:
            if params is None:
                params = {}
            if isinstance(params, dict):
                params.setdefault("token", self.token)

        resp = self._session.request(
            method=method,
            url=path,
            headers=headers,
            cookies=cookies,
            params=params,
            **kwargs,
        )

        # Raise HTTP errors with detailed response body
        if hasattr(resp, "is_error") and resp.is_error:
            error_detail = ""
            try:
                error_detail = resp.text
            except Exception:
                pass
            resp.raise_for_status()
        elif hasattr(resp, "status_code") and resp.status_code >= 400:
            resp.raise_for_status()

        return resp

    # ═══════════════════════════════════════════════════════════════════
    # 1. System Info & Status
    # ═══════════════════════════════════════════════════════════════════

    def get_info(self) -> Dict[str, Any]:
        """Fetches NetLab server system capabilities, driver info, and models."""
        resp = self._request("GET", "/api/info")
        return resp.json()

    def get_status(self) -> Dict[str, Any]:
        """Fetches driver runtime status and whether a topology is active."""
        resp = self._request("GET", "/api/net/status")
        return resp.json()

    # ═══════════════════════════════════════════════════════════════════
    # 2. Project Lifecycle
    # ═══════════════════════════════════════════════════════════════════

    def load_project(self, project_data: Union[Dict[str, Any], str]) -> Dict[str, Any]:
        """Loads a project from a dictionary, JSON file path, JSON string, or project name.

        Args:
            project_data: Project dict, file path, JSON string, or existing project name.

        Returns:
            Loaded project dictionary.
        """
        if isinstance(project_data, str):
            if os.path.isfile(project_data):
                with open(project_data, "r", encoding="utf-8") as f:
                    data = json.load(f)
            else:
                try:
                    data = json.loads(project_data)
                except Exception:
                    data = self.get_project(name=project_data)
        elif isinstance(project_data, dict):
            data = project_data
        else:
            raise ValueError(f"Unsupported project_data type: {type(project_data)}")

        self.current_project = data
        return data

    def get_project(self, name: Optional[str] = None, example: Optional[bool] = None) -> Dict[str, Any]:
        """Retrieves a project by name or returns the currently active network project."""
        if name:
            if example is not None:
                params = {"example": "true" if example else "false"}
                resp = self._request("GET", f"/api/projects/{name}", params=params)
                data = resp.json()
            else:
                try:
                    resp = self._request("GET", f"/api/projects/{name}")
                    data = resp.json()
                except Exception:
                    # Fallback to example=true if not found in custom projects
                    resp = self._request("GET", f"/api/projects/{name}", params={"example": "true"})
                    data = resp.json()
            self.current_project = data
            return data

        resp = self._request("GET", "/api/net/project")
        data = resp.json()
        if isinstance(data, dict) and data.get("project") and isinstance(data["project"], dict):
            self.current_project = data["project"]
            return data["project"]
        if self.current_project:
            return self.current_project
        return data

    def save_project(
        self,
        name: Optional[str] = None,
        project_data: Optional[Dict[str, Any]] = None,
    ) -> Dict[str, Any]:
        """Saves a project to the NetLab server disk.

        Args:
            name: Optional name for the project. If omitted, uses project name.
            project_data: Project dict to save. If omitted, uses current loaded project.

        Returns:
            Server save response containing ok status and warnings.
        """
        proj = project_data or self.current_project
        if proj is None:
            proj = self.get_project()
        if not isinstance(proj, dict):
            raise ValueError("No valid project dictionary found to save")

        target_name = name or proj.get("name") or "untitled"
        resp = self._request("PUT", f"/api/projects/{target_name}", json=proj)
        self.current_project = proj
        return resp.json()

    # ═══════════════════════════════════════════════════════════════════
    # 3. Network Emulation Control
    # ═══════════════════════════════════════════════════════════════════

    def start_network(self, project_data: Optional[Dict[str, Any]] = None) -> Dict[str, Any]:
        """Starts the virtual network topology.

        Args:
            project_data: Optional project dict. Uses current project if omitted.

        Returns:
            Network start response with driver status.
        """
        proj = project_data or self.current_project
        if proj is None:
            proj = self.get_project()
        if not isinstance(proj, dict):
            raise ValueError("No valid project dictionary found to start network")

        resp = self._request("POST", "/api/net/start", json={"project": proj})
        self.current_project = proj
        return resp.json()

    def stop_network(self) -> Dict[str, Any]:
        """Stops the currently running virtual network topology."""
        resp = self._request("POST", "/api/net/stop")
        return resp.json()

    # ═══════════════════════════════════════════════════════════════════
    # 4. Interactive Cisco IOS CLI Execution
    # ═══════════════════════════════════════════════════════════════════

    def exec_cli(self, device_id: str, commands: Union[str, List[str]]) -> Dict[str, Any]:
        """Executes one or more Cisco IOS commands against a virtual device.

        Uses `/api/device/{dev_id}/cli/exec`.

        Args:
            device_id: Device identifier (e.g. 'R1', 'Core-Switch').
            commands: Single command string (or newline-separated) or list of commands.

        Returns:
            Dict containing output, final prompt, mode, and execution results.
        """
        if isinstance(commands, list):
            payload = {"commands": commands}
        else:
            payload = {"command": str(commands)}

        resp = self._request("POST", f"/api/device/{device_id}/cli/exec", json=payload)
        return resp.json()

    # ═══════════════════════════════════════════════════════════════════
    # 5. Telemetry & PCAP Capture
    # ═══════════════════════════════════════════════════════════════════

    def get_telemetry_streams(self) -> Dict[str, Any]:
        """Fetches active L4 transport telemetry streams."""
        resp = self._request("GET", "/api/telemetry/streams")
        return resp.json()

    def get_stream(self, stream_id: str) -> Dict[str, Any]:
        """Retrieves detailed time-series telemetry samples for a specific stream."""
        encoded_id = quote(stream_id, safe="")
        resp = self._request("GET", f"/api/telemetry/stream/{encoded_id}")
        return resp.json()

    def download_pcap(self, filepath: str, stream_id: Optional[str] = None) -> str:
        """Downloads live synthesized packet capture as standard libpcap binary file.

        Args:
            filepath: Destination file path on local filesystem.
            stream_id: Optional stream filter for targeted packet capture.

        Returns:
            Resolved local file path.
        """
        params: Dict[str, Any] = {}
        if stream_id:
            params["stream_id"] = stream_id

        resp = self._request("GET", "/api/telemetry/pcap/download", params=params)

        dest_dir = os.path.dirname(os.path.abspath(filepath))
        if dest_dir:
            os.makedirs(dest_dir, exist_ok=True)

        with open(filepath, "wb") as f:
            f.write(resp.content)

        return filepath

    # ═══════════════════════════════════════════════════════════════════
    # 6. Digital Twin What-If Analysis
    # ═══════════════════════════════════════════════════════════════════

    def run_what_if_surge(self, multiplier: float) -> Dict[str, Any]:
        """Simulates traffic surge multiplier on digital twin topology.

        Args:
            multiplier: Traffic surge multiplier (e.g. 1.5, 2.0, 3.0).

        Returns:
            Surge evaluation report including risk level, bottlenecks, and health.
        """
        payload = {"multiplier": float(multiplier)}
        resp = self._request("POST", "/api/twin/what-if/surge", json=payload)
        return resp.json()

    # ═══════════════════════════════════════════════════════════════════
    # 7. Education Lab Auto-Grading
    # ═══════════════════════════════════════════════════════════════════

    def grade_lab(
        self,
        lab_id: str,
        topology: Optional[Dict[str, Any]] = None,
    ) -> Dict[str, Any]:
        """Evaluates student topology submission against NetAcad / CCNA grading rubric.

        Args:
            lab_id: Identifier of the lab (e.g. 'lab-01-basic-ip', 'lab-02-static-routing').
            topology: Optional topology submission. If omitted, uses current project.

        Returns:
            Grading evaluation report with percentage score, check items, and pass/fail.
        """
        payload: Dict[str, Any] = {"lab_id": lab_id}
        topo = topology or self.current_project
        if topo:
            payload["submission"] = topo

        resp = self._request("POST", "/api/education/grade", json=payload)
        return resp.json()

    # ═══════════════════════════════════════════════════════════════════
    # 8. Bidirectional Topology Converters
    # ═══════════════════════════════════════════════════════════════════

    def import_cisco_pkt(self, file_or_content: Union[str, bytes, Dict[str, Any]]) -> Dict[str, Any]:
        """Imports Cisco Packet Tracer (.pkt/.pka XML or JSON) and converts to NetLab format.

        Args:
            file_or_content: Path to .pkt file, raw XML/JSON string, bytes, or dict.

        Returns:
            Converted NetLab project dictionary.
        """
        if isinstance(file_or_content, str) and os.path.isfile(file_or_content):
            with open(file_or_content, "rb") as f:
                content_bytes = f.read()
            resp = self._request(
                "POST",
                "/api/convert/import/cisco",
                content=content_bytes,
                headers={"Content-Type": "application/octet-stream"},
            )
        elif isinstance(file_or_content, bytes):
            resp = self._request(
                "POST",
                "/api/convert/import/cisco",
                content=file_or_content,
                headers={"Content-Type": "application/octet-stream"},
            )
        elif isinstance(file_or_content, str):
            resp = self._request(
                "POST",
                "/api/convert/import/cisco",
                content=file_or_content.encode("utf-8"),
                headers={"Content-Type": "application/xml"},
            )
        elif isinstance(file_or_content, dict):
            resp = self._request("POST", "/api/convert/import/cisco", json=file_or_content)
        else:
            raise ValueError(f"Unsupported file_or_content type: {type(file_or_content)}")

        project = resp.json()
        self.current_project = project
        return project

    def import_cml_yaml(self, yaml_text: Union[str, bytes, Dict[str, Any]]) -> Dict[str, Any]:
        """Imports Cisco Modeling Labs (CML) / GNS3 topology YAML into NetLab format.

        Args:
            yaml_text: Path to YAML file, YAML string, bytes, or parsed dict.

        Returns:
            Converted NetLab project dictionary.
        """
        if isinstance(yaml_text, str) and os.path.isfile(yaml_text):
            with open(yaml_text, "rb") as f:
                content_bytes = f.read()
            resp = self._request(
                "POST",
                "/api/convert/import/cml",
                content=content_bytes,
                headers={"Content-Type": "application/x-yaml"},
            )
        elif isinstance(yaml_text, bytes):
            resp = self._request(
                "POST",
                "/api/convert/import/cml",
                content=yaml_text,
                headers={"Content-Type": "application/x-yaml"},
            )
        elif isinstance(yaml_text, str):
            resp = self._request(
                "POST",
                "/api/convert/import/cml",
                content=yaml_text.encode("utf-8"),
                headers={"Content-Type": "application/x-yaml"},
            )
        elif isinstance(yaml_text, dict):
            resp = self._request("POST", "/api/convert/import/cml", json=yaml_text)
        else:
            raise ValueError(f"Unsupported yaml_text type: {type(yaml_text)}")

        project = resp.json()
        self.current_project = project
        return project

    # ═══════════════════════════════════════════════════════════════════
    # 9. Automation & Blueprint Exporters
    # ═══════════════════════════════════════════════════════════════════

    def export_pyats_testbed(
        self,
        project: Optional[Dict[str, Any]] = None,
        server_url: Optional[str] = None,
    ) -> str:
        """Generates Cisco pyATS / Genie testbed YAML for the project.

        Args:
            project: Optional project dict. Uses current project if omitted.
            server_url: Optional server URL. Defaults to client's base_url.

        Returns:
            pyATS testbed YAML formatted string.
        """
        target_proj = project or self.current_project
        target_url = server_url or self.base_url

        if target_proj is not None:
            resp = self._request(
                "POST",
                "/api/automation/pyats/testbed",
                json=target_proj,
                params={"server_url": target_url},
            )
        else:
            resp = self._request(
                "GET",
                "/api/automation/pyats/testbed",
                params={"server_url": target_url},
            )
        return resp.text

    def ping(self, src: str, dst: str, count: int = 3, timeout: float = 2.0) -> Dict[str, Any]:
        """Sends ICMP ping between two virtual network endpoints."""
        payload = {"src": src, "dst": dst, "count": count, "timeout": timeout}
        resp = self._request("POST", "/api/net/ping", json=payload)
        return resp.json()

    def traceroute(self, src: str, dst: str) -> Dict[str, Any]:
        """Traces L3 hop path between two virtual network endpoints."""
        payload = {"src": src, "dst": dst}
        resp = self._request("POST", "/api/net/traceroute", json=payload)
        return resp.json()
