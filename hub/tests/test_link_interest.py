"""Surface delivery, fake time, and real Link send-lock authorization."""

import asyncio
import json
from dataclasses import replace
from types import SimpleNamespace

import pytest
from fake_device import paired_device
from test_agents2_stream import stream, usage
from test_sessions import card, session

from orb_hub import envelope
from orb_hub.link import Link
from orb_hub.link_interest import STREAMS, allowed, duplicate_progress
from orb_hub.sessions import SessionHub


def descriptor(*streams, background=False):
    return {"version": 1, "streams": list(streams), "background": background}


class Socket:
    def __init__(self):
        self.frames = []

    async def send_str(self, text):
        self.frames.append(json.loads(text))


@pytest.fixture
async def panel(short_tmp):
    now = [10000.0]
    sessions = SessionHub(short_tmp, clock=lambda: now[0])
    provider = SimpleNamespace(subscribe=None)
    services = SimpleNamespace(
        sessions=sessions, cfg=SimpleNamespace(request_timeout=2), home=provider, nowplaying=provider
    )
    link = Link(services, Socket(), "127.0.0.1", "127.0.0.1")
    link.state, link.device_id, link.caps = "online", "orb-first", {"cards", "usage", "interest_v1", "power_hint"}
    await sessions.upsert_session(session(state="busy", updated=now[0]))
    sessions.upsert_stream(stream(at=now[0]))
    yield sessions, now, link
    await link.lifecycle.stop()
    await sessions.close()


async def drain(sessions, link):
    await asyncio.wait_for(sessions._subscribers[link].queue.join(), 1)
    frames, link.ws.frames = link.ws.frames, []
    return frames


async def test_background_initializes_cards_but_progress_stays_local_and_entry_replays(panel):
    sessions, now, link = panel
    link.interest.configure(descriptor(background=True), replay=False)
    await sessions.subscribe(link)
    frames = await drain(sessions, link)
    assert [f["m"] for f in frames] == ["sessions.snapshot"]
    for i in range(240):
        now[0] += 0.25
        sessions.upsert_stream(stream(text=f"latest{i}", at=now[0]))
        sessions.delivery.refresh(sessions._subscribers[link])
    assert not await drain(sessions, link)
    await sessions.show_card(card())
    assert [f["m"] for f in await drain(sessions, link)] == ["card.show"]
    link.interest.configure(descriptor("agents"))
    await asyncio.sleep(0)
    frames = await drain(sessions, link)
    assert next(f["m"] for f in frames if f["m"].startswith("sessions.")) == "sessions.snapshot"
    assert any(f["m"] == "card.show" for f in frames)
    assert [f["p"]["assistant"]["text"] for f in frames if f["m"] == "agent.stream"] == ["latest239"]


async def test_two_hz_latest_stream_and_no_duplicate_session_progress(panel):
    sessions, now, link = panel
    link.interest.configure(descriptor("agents"), replay=False)
    await sessions.subscribe(link)
    await drain(sessions, link)
    for i in range(1, 9):
        now[0] = 10000 + i * 0.25
        await sessions.upsert_session(session(state="busy", summary=f"text{i}", updated=now[0]))
        sessions.upsert_stream(stream(text=f"text{i}", at=now[0]))
        sessions.delivery.refresh(sessions._subscribers[link])
        frames = await drain(sessions, link)
        assert not any(f["m"] == "session.update" for f in frames)
        progress = [f for f in frames if f["m"] == "agent.stream"]
        assert len(progress) == (1 if i % 2 == 0 else 0)
        if progress:
            assert progress[0]["p"]["assistant"]["text"] == f"text{i}"
    now[0] += 0.5
    await sessions.upsert_session(session(title="Renamed", state="waiting", updated=now[0]))
    sessions.delivery.refresh(sessions._subscribers[link])
    assert any(f["m"] == "session.update" for f in await drain(sessions, link))


async def test_interest_wins_at_actual_send_lock_and_sequence_has_no_gaps(panel):
    sessions, now, link = panel
    link.interest.configure(descriptor("agents"), replay=False)
    await sessions.subscribe(link)
    await drain(sessions, link)
    await link._send_lock.acquire()
    now[0] += 0.5
    sessions.upsert_stream(stream(text="hidden", at=now[0]))
    sessions.delivery.refresh(sessions._subscribers[link])
    await asyncio.sleep(0)
    link.interest.configure(descriptor("usage"))
    link._send_lock.release()
    await asyncio.sleep(0)
    assert not any(f["m"] == "agent.stream" for f in await drain(sessions, link))
    now[0] += 0.5
    link.interest.configure(descriptor("agents"))
    await asyncio.sleep(0)
    frames = await drain(sessions, link)
    assert [f["p"]["seq"] for f in frames if f["m"] == "agent.stream"] == [2]


async def test_feeds_gate_replay_and_urgent_bypass(panel):
    sessions, _, link = panel
    link.interest.configure(descriptor(), replay=False)
    await sessions.subscribe(link)
    await drain(sessions, link)
    for name in ("usage.snapshot", "weather.state", "nowplaying.snapshot", "home.update"):
        assert not allowed(link, name)
        await link.notify(name, {})
    for name in ("card.cancel", "voice.result", "ota.available", "alarm.ring"):
        assert allowed(link, name)
    sessions.set_usage(usage(25))
    sessions.subscribe_usage(link)
    assert not await drain(sessions, link)
    link.interest.configure(descriptor("usage"))
    await asyncio.sleep(0)
    assert [f["m"] for f in await drain(sessions, link)] == ["usage.snapshot"]
    link.interest.configure(descriptor(background=True))
    link.power.configure({"power_hint": "background", "ping_interval_s": 45})
    link.power.pending.put("usage.snapshot", usage(99))
    link.power.last_flush -= 61
    await link.power.flush()
    assert not link.ws.frames


async def test_invalid_atomic_legacy_and_exact_duplicate_matching(panel):
    _, _, link = panel
    assert link.interest.configure(descriptor("agents"), replay=False)
    for value in (
        {},
        descriptor("unknown"),
        descriptor("agents", "agents"),
        {**descriptor(), "version": True},
        {**descriptor(), "version": 2},
        {**descriptor(), "background": 1},
    ):
        assert not link.interest.configure(value)
        assert link.interest.wants("agents")
    original = session(state="busy", updated=10000)
    updated = {**original, "summary": "current", "updated": 10001}
    assert duplicate_progress(link, original, updated, stream(text="current", at=10001))
    assert not duplicate_progress(link, original, {**updated, "state": "waiting"}, stream(text="current", at=10001))
    assert not duplicate_progress(link, original, updated, stream(text="different", at=10001))
    assert not duplicate_progress(link, original, {**updated, "summary": ""}, stream(text="", at=10001))
    link.interest.streams = None
    assert all(link.interest.wants(s) for s in STREAMS)
    assert not duplicate_progress(link, original, updated, stream(text="current", at=10001))
    link.caps.remove("interest_v1")
    assert not link.interest.configure(descriptor())


async def test_tls_negotiation_state_report_and_membership_card_replay(hub):
    device = await paired_device(hub)
    await device.disconnect()
    await device.connect()
    result = await device.hello(caps=["cards", "interest_v1"], interest=descriptor())
    assert "interest_v1" in result["r"]["caps"]
    assert (await device.event())[0] == "sessions.snapshot"
    await hub.sessions.upsert_session(session())
    await hub.sessions.show_card(card())
    assert (await device.event())[0] == "card.show"
    await device.send(envelope.event("state.report", {"interest": descriptor("agents")}))
    assert (await device.event())[0] == "sessions.snapshot"
    assert (await device.event())[0] == "card.show"
    await device.disconnect()


async def test_usage_entry_while_previous_write_is_pending_replays_latest_without_30s_wait(panel):
    sessions, _, link = panel
    link.interest.configure(descriptor("usage"), replay=False)
    await sessions.subscribe(link)
    await drain(sessions, link)
    await link._send_lock.acquire()
    subscriber = sessions._subscribers[link]
    subscriber.usage_sent = float("-inf")
    sessions.set_usage(usage(20))
    sessions.delivery.refresh_usage(subscriber)
    await asyncio.sleep(0)
    link.interest.configure(descriptor())
    sessions.set_usage(usage(30))
    link.interest.configure(descriptor("usage"))
    await asyncio.sleep(0)
    link._send_lock.release()
    await drain(sessions, link)
    sessions.delivery.refresh_usage(subscriber)
    frames = await drain(sessions, link)
    assert [f["p"] for f in frames if f["m"] == "usage.snapshot"] == [usage(30)]


async def test_streamless_metadata_and_reason_changes_are_preserved(panel):
    sessions, now, link = panel
    link.interest.configure(descriptor("agents"), replay=False)
    await sessions.subscribe(link)
    await drain(sessions, link)
    now[0] += 0.5
    await sessions.upsert_session(session(state="busy", reason="Need your reply", updated=now[0]))
    sessions.upsert_stream(stream(activity="Need your reply", at=now[0]))
    sessions.delivery.refresh(sessions._subscribers[link])
    assert any(f["m"] == "session.update" for f in await drain(sessions, link))
    now[0] += 0.5
    sessions.store.streams.clear()
    await sessions.upsert_session(session(state="busy", summary="No stream", updated=now[0]))
    sessions.delivery.refresh(sessions._subscribers[link])
    assert any(f["m"] == "session.update" for f in await drain(sessions, link))


async def test_home_nowplaying_weather_replay_only_on_entry_and_invalid_versions_do_not_restrict(panel):
    sessions, _, link = panel

    class Provider:
        def __init__(self):
            self.calls = 0

        async def subscribe(self, target):
            assert target is link
            self.calls += 1

    link.services = replace(link.services, home=Provider(), nowplaying=Provider())
    link.caps.update({"home", "nowplaying", "weather"})
    link.interest.configure(descriptor(), replay=False)
    await sessions.subscribe(link)
    await drain(sessions, link)
    # Exercise latest-snapshot delivery without doing provider I/O.
    sessions.delivery.weather_snapshot = lambda _: {"forecast": "latest"}
    link.interest.configure(descriptor("weather", "home", "nowplaying"))
    await asyncio.sleep(0)
    frames = await drain(sessions, link)
    assert any(f["m"] == "weather.state" for f in frames)
    assert link.services.home.calls == link.services.nowplaying.calls == 1
    link.interest.configure(descriptor("weather", "home", "nowplaying"))
    await asyncio.sleep(0)
    assert link.services.home.calls == 1
    assert not await drain(sessions, link)


async def test_new_urgent_card_keeps_session_context_on_dark_panel(panel):
    sessions, now, link = panel
    link.interest.configure(descriptor(background=True), replay=False)
    link.power.configure({"power_hint": "background", "ping_interval_s": 45})
    await sessions.subscribe(link)
    await drain(sessions, link)
    now[0] += 1
    link.power.pending.put("agent.stream", stream(text="superseded"))
    await sessions.upsert_session(
        session("new", agent="claude", state="waiting", title="Needs permission", updated=now[0])
    )
    await sessions.show_card(card(session="new"))
    frames = await drain(sessions, link)
    assert [f["m"] for f in frames] == ["sessions.snapshot", "card.show"]
    assert frames[0]["p"]["urgent"] is True
    assert any(s["id"] == "new" and s["agent"] == "claude" for s in frames[0]["p"]["sessions"])
    assert not link.power.pending.count


async def test_metadata_is_latest_and_two_hz_from_completed_writes(panel):
    sessions, now, link = panel
    link.interest.configure(descriptor("agents"), replay=False)
    await sessions.subscribe(link)
    await drain(sessions, link)
    await link._send_lock.acquire()
    for n in range(1, 4):
        now[0] += 0.5
        await sessions.upsert_session(session(state="busy", title=f"Title{n}", updated=now[0]))
        sessions.delivery.refresh(sessions._subscribers[link])
        await asyncio.sleep(0)
    assert sessions._subscribers[link].session_pending == {"s"}
    link._send_lock.release()
    assert [f["p"]["session"]["title"] for f in await drain(sessions, link) if f["m"] == "session.update"] == ["Title1"]
    sessions.delivery.refresh(sessions._subscribers[link])
    assert not await drain(sessions, link)
    now[0] += 0.5
    sessions.delivery.refresh(sessions._subscribers[link])
    assert [f["p"]["session"]["title"] for f in await drain(sessions, link) if f["m"] == "session.update"] == ["Title3"]


@pytest.mark.parametrize("force", [False, True])
async def test_rotating_100_sessions_bounds_all_focus_delivery_records(panel, monkeypatch, force):
    sessions, now, link = panel
    # Enlarge only the test store: keep every provider session alive so
    # remove_session() cannot hide a missing focus-lifetime cleanup.
    monkeypatch.setattr("orb_hub.models.MAX_SESSIONS", 128)
    link.interest.configure(descriptor("agents"), replay=False)
    await sessions.subscribe(link)
    await drain(sessions, link)
    subscriber = sessions._subscribers[link]
    for index in range(100):
        key = f"rotate-{index:03}"
        now[0] += 1
        value = session(key, state="busy", updated=now[0])
        await sessions.upsert_session(value)
        sessions.upsert_stream(stream(key, at=now[0]))
        sessions.delivery.refresh(subscriber, force=force)
        await drain(sessions, link)
        # Populate metadata write records too; snapshots alone do not use them.
        now[0] += 0.5
        await sessions.upsert_session({**value, "title": f"Renamed {index}"})
        sessions.delivery.refresh(subscriber)
        await drain(sessions, link)
        focus = set(subscriber.focus)
        assert len(focus) <= 8
        for name in (
            "values",
            "session_sent",
            "stream_sent",
            "stream_seq",
            "streams",
            "session_pending",
            "stream_pending",
            "stream_replay",
        ):
            records = getattr(subscriber, name)
            assert len(records) <= len(focus), name
            assert set(records) <= focus, name
    assert len(sessions.store.sessions) == 101


@pytest.mark.parametrize("remove_provider", [False, True])
async def test_evicted_pending_writes_do_not_restore_focus_records(panel, remove_provider):
    sessions, now, link = panel
    link.interest.configure(descriptor("agents"), replay=False)
    for index in range(7):
        await sessions.upsert_session(session(f"other-{index}", state="busy", updated=10001 + index))
    await sessions.subscribe(link)
    await drain(sessions, link)
    subscriber = sessions._subscribers[link]
    await link._send_lock.acquire()
    try:
        now[0] += 0.5
        await sessions.upsert_session(session(state="busy", title="Pending", updated=10000))
        sessions.upsert_stream(stream(text="Pending", at=now[0]))
        sessions.delivery.refresh(subscriber)
        await asyncio.sleep(0)
        assert "s" in subscriber.session_pending | subscriber.stream_pending
        if remove_provider:
            await sessions.remove_session("s")
        else:
            await sessions.upsert_session(session("incoming", state="waiting", updated=now[0]))
            sessions.delivery.refresh(subscriber, force=True)
            assert "s" not in subscriber.focus
    finally:
        link._send_lock.release()
    await drain(sessions, link)
    assert ("s" not in sessions.store.sessions) == remove_provider
    for name in ("session_sent", "stream_sent", "stream_seq", "session_pending", "stream_pending", "stream_replay"):
        assert "s" not in getattr(subscriber, name), name
        assert set(getattr(subscriber, name)) <= set(subscriber.focus), name


async def test_entering_stack_agents_feed_replays_existing_card_context_and_keeps_it_current(panel):
    sessions, now, link = panel
    link.interest.configure(descriptor(), replay=False)
    await sessions.subscribe(link)
    await sessions.show_card(card(body=""))
    await drain(sessions, link)
    now[0] += 1
    await sessions.upsert_session(session(project="Current project", state="waiting", updated=now[0]))
    sessions.delivery.refresh(sessions._subscribers[link])
    assert not await drain(sessions, link)
    # Stack's default device policy now requests agents as well as its two
    # card feeds; entering it must not need a new card.show from the provider.
    link.interest.configure(descriptor("agents", "usage", "nowplaying"))
    await asyncio.sleep(0)
    frames = await drain(sessions, link)
    snapshot = next(f for f in frames if f["m"] == "sessions.snapshot")
    context = next(s for s in snapshot["p"]["sessions"] if s["id"] == "s")
    assert (context["project"], context["state"]) == ("Current project", "waiting")
    assert any(f["m"] == "card.show" and f["p"]["body"] == "" for f in frames)
    now[0] += 0.5
    await sessions.upsert_session(session(project="New project", state="waiting", updated=now[0]))
    sessions.delivery.refresh(sessions._subscribers[link])
    frames = await drain(sessions, link)
    assert any(f["m"] == "session.update" and f["p"]["session"]["project"] == "New project" for f in frames)
