"""NetLab Cisco IOS CLI emulator package."""

__all__ = ["CiscoIOSEmulator", "InterfaceConfig", "PromptMode", "cli_router", "cli_manager"]


def __getattr__(name):
    if name in ("CiscoIOSEmulator", "InterfaceConfig", "PromptMode"):
        from lab.cli import cisco_ios
        return getattr(cisco_ios, name)
    if name in ("cli_router", "cli_manager"):
        from lab.cli import api
        return getattr(api, name)
    raise AttributeError(f"module {__name__!r} has no attribute {name!r}")
