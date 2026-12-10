"""Browser origin, host, and token checks shared by HTTP mutations, routers, and WebSockets."""

import secrets
from urllib.parse import urlsplit

from fastapi import HTTPException, Request

COOKIE = "netlab_token"


def same_origin(origin, url):
    """Non-browser clients omit Origin; browsers must match the served origin.

    Token authentication remains required by the CLI, including localhost.
    Host-based comparison alone is not authentication or DNS-rebinding protection.
    """
    if origin is None:
        return True
    try:
        source, target = urlsplit(origin), urlsplit(str(url))
        target_scheme = {"ws": "http", "wss": "https"}.get(target.scheme, target.scheme)

        def port(u, scheme):
            return u.port or (443 if scheme == "https" else 80)

        return (
            source.scheme in ("http", "https")
            and source.scheme == target_scheme
            and bool(source.hostname)
            and bool(target.hostname)
            and source.hostname == target.hostname
            and port(source, source.scheme) == port(target, target_scheme)
            and not source.username
            and not source.password
            and source.path in ("", "/")
            and not source.query
            and not source.fragment
        )
    except ValueError:
        return False


def extract_host(headers) -> str:
    """Extract normalized lowercase hostname (supporting IPv6 literals) from Host header."""
    raw_host = (headers.get("host") or "").strip()
    if not raw_host or any(c in raw_host for c in ("@", "/", "\\", "?", "#")) or any(c.isspace() for c in raw_host):
        return ""
    try:
        parsed = urlsplit(f"//{raw_host}")
        if parsed.username is not None or parsed.password is not None:
            return ""
        if parsed.path or parsed.query or parsed.fragment:
            return ""
        _ = parsed.port  # validate port number if present (raises ValueError on invalid port)
        return (parsed.hostname or "").lower()
    except ValueError:
        return ""


def host_allowed(headers, allowed_hosts) -> bool:
    """Return True if allowed_hosts is unset or the request Host header matches."""
    if not allowed_hosts:
        return True
    return extract_host(headers) in allowed_hosts


def authorized_token(cookies, query, expected_token) -> bool:
    """Constant-time token check across cookie and query parameter."""
    if not expected_token:
        return True
    t = cookies.get(COOKIE) or query.get("token")
    return bool(t) and secrets.compare_digest(t, expected_token)


def is_cross_site_fetch(headers) -> bool:
    """Detect browser cross-site fetches via Sec-Fetch-Site."""
    return (headers.get("sec-fetch-site") or "").strip().lower() == "cross-site"


def require_mutation_auth(request: Request) -> None:
    """Defense-in-depth dependency for mutating endpoints on sub-routers."""
    if request.method not in ("GET", "HEAD", "OPTIONS"):
        if is_cross_site_fetch(request.headers) or not same_origin(request.headers.get("origin"), request.url):
            raise HTTPException(status_code=403, detail="Origin denied")
    app = getattr(request, "app", None)
    state = getattr(app, "state", None) if app is not None else None
    token = getattr(state, "token", None) if state is not None else None
    allowed_hosts = getattr(state, "allowed_hosts", None) if state is not None else None
    if not token and not host_allowed(request.headers, allowed_hosts):
        raise HTTPException(status_code=400, detail="Invalid Host header")
    if token and not authorized_token(request.cookies, request.query_params, token):
        raise HTTPException(status_code=401, detail="token kerak: http://host:port/?token=...")
