"""Regression tests for Wave A4 hub reliability:
- Live approval cards replay after focus change snapshots and deferred snapshots
- Supervised workers survive local errors with backoff and report tracebacks
- Hot path get_prefs caching in memory
"""

import asyncio
import logging
from unittest.mock import MagicMock

import pytest
from test_session_focus import CaptureLink, flush
from test_sessions import card, session

from orb_hub.lifecycle import LifecycleSupervisor
from orb_hub.link_power import PowerDelivery
from orb_hub.session_store import SessionStore
from orb_hub.sessions import SessionHub
from orb_hub.weather import WeatherLocation, WeatherProvider
from orb_hub.weather_delivery import WeatherBridge


@pytest.fixture
async def hub(short_tmp):
    sessions = SessionHub(short_tmp)
    await sessions.start()
    yield sessions
    await sessions.close()


async def test_live_card_replayed_after_focus_change_snapshot(hub):
    """P0: Live approval cards must not vanish when focus changes.

    The card replay must follow the replacement snapshot chunks immediately
    in the same ordered queue, preceding sessions.summary.
    """
    await hub.upsert_session(session("s1", state="waiting"))
    await hub.show_card(card("c1", session="s1", kind="approval"), source="codex")
    link = CaptureLink()
    await hub.subscribe(link)
    events = await flush(hub, link)
    assert any(e[0] == "card.show" and e[1]["id"] == "c1" for e in events)

    # Now a new session enters focus, forcing a replacement snapshot
    await hub.upsert_session(session("s2", state="busy"))
    events2 = await flush(hub, link, tick=True)

    method_names = [e[0] for e in events2]
    assert "sessions.snapshot" in method_names
    assert "card.show" in method_names

    # Verify ordering: card.show must follow sessions.snapshot and precede sessions.summary
    snapshot_idx = max(i for i, name in enumerate(method_names) if name == "sessions.snapshot")
    card_idx = method_names.index("card.show")
    summary_idx = method_names.index("sessions.summary")
    assert snapshot_idx < card_idx < summary_idx
    assert events2[card_idx][1]["id"] == "c1"


async def test_deferred_snapshot_replays_cards_in_background_mode():
    """Background deferred snapshot path: live cards replay when batch flushes."""
    sent = []

    class MockLink:
        device_id = "dev-power"
        caps = frozenset({"cards", "power_hint"})
        state = "online"

        async def send(self, obj):
            sent.append(obj)

    link = MockLink()
    power = PowerDelivery(link)
    power.have_sessions = True
    power.hint = "background"

    # In background mode, snapshot is deferred
    snapshot_chunk = {"sessions": [{"id": "s1"}], "reset": True, "more": False}
    assert power.defer("sessions.snapshot", snapshot_chunk) is True
    assert power.pending.count == 1
    assert power._deferred_snapshot is True

    # Flush deferred events (e.g. device wake or batch interval)
    events = power.pending.drain()
    assert len(events) == 1
    obj = {"t": "evt", "m": events[0]["m"], "p": events[0]["p"]}
    prepared = power.prepare(obj, lambda m, p: True)
    assert prepared is not None
    # Replay cards must be triggered for deferred snapshots
    assert power.replay_cards is True
    assert power._deferred_snapshot is False


async def test_weather_worker_survives_lookup_error_and_shows_unavailable(short_tmp):
    """P0: Weather worker must survive LookupError, not die, and show 'Weather unavailable'."""
    sessions = SessionHub(short_tmp)
    await sessions.start()
    loc = WeatherLocation(name="TestCity", latitude=10.0, longitude=20.0)

    async def failing_fetch(_url, _params):
        raise LookupError("simulated dependency failure")

    provider = WeatherProvider(loc, fetch_json=failing_fetch)
    bridge = WeatherBridge(sessions, provider=provider)
    await bridge.start()
    try:
        link = CaptureLink("orb-weather")
        link.caps = {"cards", "weather"}
        bridge.subscribe(link)
        # Allow worker tick and coalescing
        await asyncio.sleep(0.6)
        assert not bridge._worker.done(), "Weather worker must not exit loop on local error"
        events = await flush(sessions, link)
        weather_events = [e for e in events if e[0] == "weather.state"]
        assert weather_events, "Device must receive weather.state"
        latest = weather_events[-1][1]
        assert latest["label"] == "Weather unavailable"
        assert latest["available"] is False
        assert latest["stale"] is True
    finally:
        await bridge.stop()
        await sessions.close()


async def test_weather_worker_traceback_rate_limiting(caplog):
    """Weather worker logs one full traceback per distinct error with rate limiting."""
    sessions = MagicMock()
    bridge = WeatherBridge(sessions)
    error1 = LookupError("same error")

    with caplog.at_level(logging.WARNING):
        bridge._log_error(error1)
        assert "LookupError" in caplog.text
        # Second immediate call with identical error should be throttled
        caplog.clear()
        bridge._log_error(error1)
        assert "throttled" in caplog.text


async def test_sessions_worker_survives_oversized_stream_wire_limit(hub):
    """Sessions delivery worker must not die if check_wire raises inside refresh_streams."""
    link = CaptureLink()
    await hub.subscribe(link)
    await hub.upsert_session(session("s1", state="busy"))
    await flush(hub, link, tick=True)

    # Inject an oversized stream that violates MAX_EXTENSION_MESSAGE (4096 bytes)
    hub.store.streams["s1"] = {"session": "s1", "assistant": "x" * 5000}

    # Wait for session worker iteration
    await asyncio.sleep(0.35)
    assert not hub._worker.done(), "Sessions delivery worker must not die on LinkError"


async def test_prefs_cache_avoids_sqlite_on_event_loop_and_invalidates_on_set_prefs(short_tmp):
    """Hot path: get_prefs hits in-memory cache and invalidates on set_prefs."""
    store = SessionStore(short_tmp)
    assert "dev1" not in store._prefs_cache
    p1 = store.get_prefs("dev1")
    assert p1["idle_minutes"] == 10
    assert "dev1" in store._prefs_cache

    # Subsequent reads return cached prefs
    p2 = store.get_prefs("dev1")
    assert p2 == p1

    # Setting preferences updates SQLite and updates/invalidates cache
    p3 = await store.set_prefs("dev1", {"idle_minutes": 25})
    assert p3["idle_minutes"] == 25
    assert store._prefs_cache["dev1"]["idle_minutes"] == 25
    assert store.get_prefs("dev1")["idle_minutes"] == 25


async def test_lifecycle_supervisor_unlimited_restarts_and_tracebacks(caplog):
    """LifecycleSupervisor logs tracebacks and keeps restarting with capped backoff."""
    supervisor = LifecycleSupervisor("test-owner")
    failures = 0
    entered_event = asyncio.Event()

    async def flapping_worker():
        nonlocal failures
        failures += 1
        if failures >= 4:
            entered_event.set()
            await asyncio.sleep(10)
        raise ValueError("simulated worker failure")

    with caplog.at_level(logging.ERROR):
        task = supervisor.run(flapping_worker, name="flapping-worker", restarts=None, delay=0.01, max_delay=0.05)
        await asyncio.wait_for(entered_event.wait(), timeout=2.0)
        assert failures >= 4, "Supervisor must restart more than 2 times when restarts=None"
        assert not task.done(), "Worker task should still be running"
        assert "flapping-worker failed (ValueError)" in caplog.text
        assert "File " in caplog.text  # Sanitized traceback frames logged
        await supervisor.stop()
