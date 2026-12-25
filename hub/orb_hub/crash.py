"""Bounded panic receipts retained after the next state sample replaces live state."""

import re

_ERROR = re.compile(r"[A-Z][A-Z0-9_]{0,63}\Z")
_SHA = re.compile(r"[0-9a-f]{64}\Z")
_BREADCRUMB_NUMBERS = (
    "fault",
    "progress",
    "progress_age_ms",
    "lock_hold_ms",
    "display_age_ms",
    "uptime_ms",
    "cache_illegal",
    "cache_access0",
    "cache_access1",
)


def _uint32(value: object) -> bool:
    return type(value) is int and 0 <= value <= 0xFFFFFFFF


def _printable(value: object, limit: int, *, empty: bool = False) -> bool:
    return (
        isinstance(value, str)
        and (empty or bool(value))
        and len(value) <= limit
        and all(32 <= ord(c) <= 126 for c in value)
    )


def _metadata(value: dict) -> str | None:
    parts = []
    for field in ("reset_reason", "cause", "vaddr"):
        if field in value:
            if not _uint32(value[field]):
                return None
            number = value[field]
            parts.append(f"{field}={number}" if field == "reset_reason" else f"{field}=0x{number:08x}")
    if "firmware" in value:
        if not _printable(value["firmware"], 63):
            return None
        parts.append(f"firmware={value['firmware']}")
    if "elf_sha256" in value:
        sha = value["elf_sha256"]
        if not isinstance(sha, str) or not _SHA.fullmatch(sha):
            return None
        parts.append(f"elf_sha256={sha}")
    if "breadcrumb" in value:
        crumb = value["breadcrumb"]
        if (
            not isinstance(crumb, dict)
            or not all(_uint32(crumb.get(field)) for field in _BREADCRUMB_NUMBERS)
            or crumb["fault"] > 3
            or not _printable(crumb.get("lock_owner"), 16, empty=True)
        ):
            return None
        parts.extend(f"{field}={crumb[field]}" for field in _BREADCRUMB_NUMBERS)
        parts.append(f"lock_owner={crumb['lock_owner']}")
    return " " + " ".join(parts) if parts else ""


def crash_note(value: object) -> str | None:
    if not isinstance(value, dict):
        return None
    metadata = _metadata(value)
    if metadata is None:
        return None
    error = value.get("error")
    if "error" in value:
        if not isinstance(error, str) or not _ERROR.fullmatch(error):
            return None
        return f"panic: crash summary unavailable: {error}{metadata}"
    task, pc, backtrace = value.get("task"), value.get("pc"), value.get("backtrace")
    corrupted = value.get("corrupted")
    if not isinstance(task, str):
        return None
    try:
        task_bytes = len(task.encode("utf-8"))
    except UnicodeEncodeError:
        return None

    if (
        not task
        or task_bytes > 16
        or any(ord(c) < 32 or ord(c) == 127 for c in task)
        or not _uint32(pc)
        or not isinstance(backtrace, list)
        or not 1 <= len(backtrace) <= 16
        or not all(_uint32(item) for item in backtrace)
        or not isinstance(corrupted, bool)
    ):
        return None
    trace = " ".join(f"0x{item:08x}" for item in backtrace)
    return f"panic: task={task} pc=0x{pc:08x} bt={trace} corrupted={int(corrupted)}{metadata}"
