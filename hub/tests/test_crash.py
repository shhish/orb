"""Panic receipts survive the next normal state sample in the device's log."""

import pytest
from fake_device import paired_device

from orb_hub.crash import crash_note

SUMMARY = {"task": "sound_prefs", "pc": 0x42000000, "backtrace": [0x42000000, 0x42001000], "corrupted": False}


def test_crash_note_is_compact_and_bounded():
    assert crash_note(SUMMARY) == ("panic: task=sound_prefs pc=0x42000000 bt=0x42000000 0x42001000 corrupted=0")
    assert crash_note({**SUMMARY, "corrupted": True}).endswith("corrupted=1")
    assert crash_note({"error": "ESP_ERR_NOT_FOUND"}) == "panic: crash summary unavailable: ESP_ERR_NOT_FOUND"


@pytest.mark.parametrize(
    "value",
    [
        None,
        [],
        {},
        {**SUMMARY, "pc": True},
        {**SUMMARY, "pc": -1},
        {**SUMMARY, "pc": 0x100000000},
        {**SUMMARY, "backtrace": []},
        {**SUMMARY, "backtrace": [True]},
        {**SUMMARY, "backtrace": [0x42000000] * 17},
        {**SUMMARY, "task": "x" * 17},
        {**SUMMARY, "task": "\nforged log"},
        {**SUMMARY, "task": "é" * 9},
        {**SUMMARY, "task": "\ud800"},
        {**SUMMARY, "corrupted": 1},
        {"error": "ESP_FAIL\nforged log"},
    ],
)
def test_malformed_crash_does_not_forge_a_log_entry(value):
    assert crash_note(value) is None


async def test_first_state_crash_is_retained_after_later_state(hub):
    device = await paired_device(hub)
    try:
        await device.send({"t": "evt", "m": "state.report", "p": {"crash": SUMMARY}})
        await device.send({"t": "evt", "m": "state.report", "p": {"uptime_s": 90}})
        await device.request("ota.check")
        assert hub.store.get(device.device_id).state == {"uptime_s": 90}
        text = hub.devlogs.path(device.device_id).read_text()
        assert "[hub] panic: task=sound_prefs pc=0x42000000 bt=0x42000000 0x42001000 corrupted=0" in text
        assert text.count("[hub] panic:") == 1
    finally:
        await device.aclose()


EXTENDED = {
    **SUMMARY,
    "reset_reason": 6,
    "firmware": "0.5.10-test",
    "elf_sha256": "ab" * 32,
    "cause": 7,
    "vaddr": 0xDEADBEEF,
    "breadcrumb": {
        "fault": 3,
        "progress": 42,
        "progress_age_ms": 3001,
        "lock_hold_ms": 3001,
        "display_age_ms": 0xFFFFFFFF,
        "uptime_ms": 60000,
        "cache_illegal": 32,
        "cache_access0": 1,
        "cache_access1": 0,
        "lock_owner": "ui",
    },
}


def test_watchdog_metadata_and_missing_or_stale_dump():
    note = crash_note(EXTENDED)
    assert "reset_reason=6" in note
    assert "cause=0x00000007 vaddr=0xdeadbeef" in note
    assert "cache_illegal=32" in note and "lock_owner=ui" in note
    assert len(note) < 1024
    for error in ("ESP_ERR_NOT_FOUND", "STALE_COREDUMP"):
        receipt = {k: v for k, v in EXTENDED.items() if k not in SUMMARY}
        note = crash_note({**receipt, "error": error})
        assert error in note and "reset_reason=6" in note and "lock_owner=ui" in note
        assert "pc=" not in note


@pytest.mark.parametrize(
    ("field", "bad"),
    [
        ("cause", True),
        ("vaddr", -1),
        ("reset_reason", 2**32),
        ("firmware", "x\nforged"),
        ("firmware", "x" * 64),
        ("elf_sha256", "a" * 65),
        ("breadcrumb", {}),
        ("breadcrumb", None),
    ],
)
def test_rejects_invalid_extended_metadata(field, bad):
    assert crash_note({**EXTENDED, field: bad}) is None
    assert crash_note({**EXTENDED, "error": "ESP_ERR_NOT_FOUND", field: bad}) is None


@pytest.mark.parametrize("field", list(EXTENDED["breadcrumb"]))
def test_rejects_invalid_breadcrumb_fields(field):
    crumb = {**EXTENDED["breadcrumb"], field: "\nforged" if field == "lock_owner" else True}
    assert crash_note({**EXTENDED, "breadcrumb": crumb}) is None


async def test_watchdog_crash_is_retained(hub):
    device = await paired_device(hub)
    try:
        await device.send({"t": "evt", "m": "state.report", "p": {"crash": EXTENDED}})
        await device.send({"t": "evt", "m": "state.report", "p": {"uptime_s": 90}})
        await device.request("ota.check")
        text = hub.devlogs.path(device.device_id).read_text()
        assert "cause=0x00000007" in text and "cache_illegal=32" in text
        assert "lock_owner=ui" in text
    finally:
        await device.aclose()


def test_crash_log_failure_does_not_break_link():
    from types import SimpleNamespace
    from unittest.mock import Mock

    from orb_hub.link import Link

    fake = SimpleNamespace(
        device_id="orb-020000abcdef",
        label="test",
        services=SimpleNamespace(devlogs=SimpleNamespace(note=Mock(side_effect=OSError("disk full")))),
    )
    Link._record_crash(fake, {"crash": EXTENDED})
    fake.services.devlogs.note.assert_called_once()
