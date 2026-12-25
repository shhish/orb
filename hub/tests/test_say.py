"""To-dos said to the Orb, their outbox, and the day on its ring."""

import asyncio
import json
from datetime import UTC, date, datetime, timedelta

import pytest
from test_home import wait_until

from orb_hub.agenda import Agenda, plain, upcoming
from orb_hub.assistant import _meant
from orb_hub.envelope import LinkError
from orb_hub.switchboard import Switchboard, SwitchboardError
from orb_hub.todos import TodoDesk, make_reminder, make_todo, parse_todo, salvage_todo

NOW = datetime(2026, 12, 23, 23, 0)  # a Wednesday


@pytest.mark.parametrize(
    ("phrase", "title", "day"),
    [
        ("Remind me to water the plants tomorrow.", "Water the plants", "Tomorrow"),
        ("remind me tomorrow to call Sam", "Call Sam", "Tomorrow"),
        ("Add milk to my list", "Milk", "Inbox"),
        ("add milk to the list for today", "Milk", "Today"),
        ("Can you remind me to email Priya on Friday?", "Email Priya", "Friday"),
        ("put call the bank on my to do list tomorrow", "Call the bank", "Tomorrow"),
        ("add review the Orb to Duet", "Review the Orb", "Inbox"),
        ("I need to book the dentist later", "Book the dentist", "Later"),
        ("remind me to buy milk tomorrow please", "Buy milk", "Tomorrow"),
        ("don’t let me forget to take the bins out tonight", "Take the bins out", "Today"),
    ],
)
def test_what_was_meant(phrase, title, day):
    todo = parse_todo(phrase, NOW)
    assert (todo.title, todo.stops[todo.stop][0]) == (title, day)


@pytest.mark.parametrize(
    "phrase",
    [
        "how long do I boil an egg",
        "what's on my list",
        "I need to know the capital of Peru",
        "remind me at five to six to call Sam",
        "remind me tonight at twelve to lock up",
        "remind me to stretch in an hour and a half",
        "remind me at 6 every day to stretch",
        "add call Sam at five to my list",
        "remind me to",
        "remind me what's on my calendar",
        "remind me who directed Dune",
        "remind me how long to boil an egg",
        "remind me to pay rent on the 5th",
        "add pay rent to my list on May 5th",
        "remind me to call Sam every Monday",
        "I called the bank to my to-do list for Friday.",  # misheard: the model's to untangle
        "remind me to fix the gate this weekend",
        "put renew my passport on my list for next week",
        "add a task for Duet, polish the inbox",
        "add",
        "tell the iPlex session to add a test",
    ],
)
def test_what_is_not_a_todo(phrase):
    assert parse_todo(phrase, NOW) is None


def test_days_are_dates_and_saturday_never_repeats_tomorrow():
    stops = dict(parse_todo("add milk to my list", NOW).stops)
    assert stops == {
        "Inbox": "inbox",
        "Today": "today",
        "Tomorrow": "2026-12-24",
        "Saturday": "2026-12-26",
        "Later": "later",
    }
    friday = [name for name, _ in parse_todo("add milk to my list", datetime(2026, 12, 25, 9)).stops]
    assert friday == ["Inbox", "Today", "Tomorrow", "Monday", "Later"]


@pytest.mark.parametrize(
    ("when", "stop", "name", "value"),
    [
        ("2026-12-23", 1, "Today", "today"),
        ("2026-12-24", 2, "Tomorrow", "2026-12-24"),
        ("2026-12-28", 3, "Monday", "2026-12-28"),
        ("2027-01-15", 3, "Jan 15", "2027-01-15"),
        ("2026-01-05", 3, "Jan 5", "2027-01-05"),
        ("whenever", 0, "Inbox", "inbox"),
    ],
)
def test_a_day_the_model_named(when, stop, name, value):
    todo = make_todo("renew the passport", when, NOW)
    assert (todo.stop, *todo.stops[todo.stop]) == (stop, name, value)


@pytest.mark.parametrize(
    ("chunks", "fields"),
    [
        (["TO", "DO|Call the bank|2026", "-12-25"], [["TODO", "Call the bank", "2026-12-25"]]),
        (["TIMER|300\n"], [["TIMER", "300"]]),
        (["TODO|Milk|inbox\nTODO|Eggs|today"], [["TODO", "Milk", "inbox"], ["TODO", "Eggs", "today"]]),
        (["Today is", " Wednesday."], None),
        (["T", "imes Square."], None),
        (["TODO"], None),
        (["TODO|Milk|inbox\n", "I've added that for you."], [["TODO", "Milk", "inbox"]]),
        (["TIMER|600\nTODO|Eggs|today"], [["TIMER", "600"], ["TODO", "Eggs", "today"]]),
    ],
)
async def test_an_answer_is_never_swallowed(chunks, fields):
    async def deltas():
        for chunk in chunks:
            yield chunk

    found, rest = await _meant(deltas())
    assert found == fields
    if fields is None:
        assert "".join([chunk async for chunk in rest]) == "".join(chunks)


@pytest.mark.parametrize(
    ("phrase", "title"),
    [
        ("Note to self, return the library books.", "Note to self, return the library books"),
        ("I called the bank to my to-do list for Friday.", "I called the bank to my to-do list for Friday"),
        ("What's on my list?", None),
        ("how do I add a contact", None),
        ("Tell me a story", None),
    ],
)
def test_with_the_model_away_nothing_said_is_lost(phrase, title):
    todo = salvage_todo(phrase, NOW)
    assert (todo.title if todo else None) == title


class FakeTools:
    def __init__(self, failures=0):
        self.failures = failures
        self.calls = []
        self.result = {"events": []}

    async def call(self, tool, params):
        self.calls.append((tool, params))
        if self.failures:
            self.failures -= 1
            raise SwitchboardError("denied")
        return self.result


@pytest.fixture
async def desk(tmp_path):
    notices = []
    tools = FakeTools()
    desk = TodoDesk(tools, tmp_path / "outbox.json", notice=lambda *a: notices.append(a), retry=(0.01,), today=NOW.date)
    await desk.start()
    yield desk, tools, notices
    await desk.close()


async def test_the_rim_moves_it_and_letting_go_sends_it(desk):
    desk, tools, notices = desk
    desk.hold("one", 1, parse_todo("add milk to my list", NOW))
    desk.request("one", {"stream": 1, "action": "move", "stop": 1})
    await asyncio.sleep(0.02)
    assert tools.calls == []
    desk.request("one", {"stream": 1, "action": "keep", "stop": 2})
    await wait_until(lambda: tools.calls)
    assert tools.calls == [("duet_add", {"title": "Milk", "when": "2026-12-24"})]
    await wait_until(lambda: json.loads(desk.path.read_text()) == [])
    assert notices == []
    with pytest.raises(LinkError):
        desk.request("one", {"stream": 1, "action": "undo", "stop": 2})


async def test_undo_leaves_no_trace(desk):
    desk, tools, _ = desk
    desk.hold("one", 1, parse_todo("add milk to my list", NOW))
    desk.request("one", {"stream": 1, "action": "undo", "stop": 0})
    await asyncio.sleep(0.02)
    assert tools.calls == [] and not desk.path.exists()


async def test_saying_another_keeps_the_first(desk):
    desk, tools, _ = desk
    desk.hold("one", 1, parse_todo("add milk to my list", NOW))
    desk.hold("one", 2, parse_todo("add eggs to my list", NOW))
    await wait_until(lambda: tools.calls)
    assert tools.calls[0][1]["title"] == "Milk"


@pytest.mark.parametrize("change", [{"stop": 9}, {"stop": True}, {"stop": -1}, {"action": "burn"}])
async def test_bad_changes_are_refused(desk, change):
    desk, _, _ = desk
    desk.hold("one", 1, parse_todo("add milk to my list", NOW))
    with pytest.raises(LinkError):
        desk.request("one", {"stream": 1, "action": "move", "stop": 1, **change})


async def test_a_refused_todo_waits_says_so_once_and_arrives(desk):
    desk, tools, notices = desk
    tools.failures = 3
    desk.hold("one", 1, parse_todo("add milk to my list", NOW))
    desk.request("one", {"stream": 1, "action": "keep", "stop": 0})
    await wait_until(lambda: len(tools.calls) == 4)
    assert notices == [("one", "Not in Duet yet")]
    await wait_until(lambda: json.loads(desk.path.read_text()) == [])


@pytest.mark.parametrize(
    ("at", "names", "stop"),
    [
        ("2026-12-24T18:00", ["Thu 5:30 PM", "Thu 5:45 PM", "Thu 6:00 PM", "Thu 6:15 PM", "Thu 6:30 PM"], 2),
        ("2026-12-23T23:20", ["11:05 PM", "11:20 PM", "11:35 PM", "11:50 PM"], 1),  # what has passed is not offered
        ("2026-12-23T23:00", ["11:01 PM", "11:16 PM", "11:31 PM"], 0),  # "in a minute" is not tomorrow
        ("2026-12-29T09:00", ["Tue 8:30 AM", "Tue 8:45 AM", "Tue 9:00 AM", "Tue 9:15 AM", "Tue 9:30 AM"], 2),
        (
            "2026-12-30T10:00",
            ["Dec 30 9:30 AM", "Dec 30 9:45 AM", "Dec 30 10:00 AM", "Dec 30 10:15 AM", "Dec 30 10:30 AM"],
            2,
        ),
        ("2026-12-23T18:00", ["Thu 5:30 PM", "Thu 5:45 PM", "Thu 6:00 PM", "Thu 6:15 PM", "Thu 6:30 PM"], 2),
    ],
)
def test_a_reminder_moves_by_the_quarter_hour(at, names, stop):
    reminder = make_reminder("call Sam", at, NOW)
    assert [name for name, _ in reminder.stops] == names and reminder.stop == stop
    assert reminder.params()["list"] == "Reminders" and all(len(name) <= 16 for name in names)


DAY, NIGHT = datetime(2026, 12, 23, 10, 0), datetime(2026, 12, 24, 0, 42)  # Wednesday morning, and past midnight


@pytest.mark.parametrize(
    ("phrase", "now", "title", "due"),
    [
        ("Remind me in five minutes to check the oven.", DAY, "Check the oven", "2026-12-23T10:05"),
        ("remind me to stretch in half an hour", DAY, "Stretch", "2026-12-23T10:30"),
        ("remind me to stretch in 20 minutes", DAY, "Stretch", "2026-12-23T10:20"),
        ("remind me in forty-five minutes to leave", DAY, "Leave", "2026-12-23T10:45"),
        ("remind me in an hour to call Sam", DAY, "Call Sam", "2026-12-23T11:00"),
        ("remind me at five to call Sam", DAY, "Call Sam", "2026-12-23T17:00"),
        ("remind me at five to call Sam", NIGHT, "Call Sam", "2026-12-24T17:00"),
        ("remind me at 2 to check the oven", NIGHT, "Check the oven", "2026-12-24T02:00"),
        ("remind me at 5:15 to leave", NIGHT, "Leave", "2026-12-24T17:15"),
        ("remind me at quarter past five to leave", DAY, "Leave", "2026-12-23T17:15"),
        ("remind me at half past eleven to leave", DAY, "Leave", "2026-12-23T11:30"),
        ("remind me to leave at eight thirty", DAY, "Leave", "2026-12-23T20:30"),
        ("remind me at 9 to leave", NIGHT, "Leave", "2026-12-24T09:00"),
        ("remind me at 11 to go to bed", NOW, "Go to bed", "2026-12-24T11:00"),
        ("remind me at 12:15 to go to bed", NOW, "Go to bed", "2026-12-24T00:15"),
        ("remind me at 6 a.m. to run", DAY, "Run", "2026-12-24T06:00"),
        ("remind me to call Sam at 6 p.m.", DAY, "Call Sam", "2026-12-23T18:00"),
        ("remind me to call Sam tonight at 8.", NIGHT, "Call Sam", "2026-12-24T20:00"),
        ("remind me at noon to eat lunch", DAY, "Eat lunch", "2026-12-23T12:00"),
        ("remind me at midnight to call Sam", DAY, "Call Sam", "2026-12-24T00:00"),
        ("remind me tomorrow at five to call Sam", DAY, "Call Sam", "2026-12-24T17:00"),
        ("remind me to call Sam tomorrow morning at 6", DAY, "Call Sam", "2026-12-24T06:00"),
        ("remind me on Friday at 9 to email Priya", DAY, "Email Priya", "2026-12-25T09:00"),
        ("can you remind me at 17:30 to leave please", DAY, "Leave", "2026-12-23T17:30"),
        ("remind me at 7 in the evening about the match", DAY, "The match", "2026-12-23T19:00"),
    ],
)
def test_a_clock_time_is_worked_out_without_the_model(phrase, now, title, due):
    reminder = parse_todo(phrase, now)
    assert reminder is not None and reminder.list == "Reminders"
    assert (reminder.title, reminder.stops[reminder.stop][1][:16]) == (title, due)


@pytest.mark.parametrize("at", ["", "six", "2020-01-01T10:00", "2029-01-01T10:00"])
def test_a_time_that_makes_no_sense_is_refused(at):
    assert make_reminder("call Sam", at, NOW) is None


async def test_a_reminder_goes_to_the_default_list(tmp_path):
    class Lists(FakeTools):
        async def call(self, tool, params):
            self.calls.append((tool, params))
            return {"lists": [{"id": "a", "default": False}, {"id": "b", "default": True, "writable": True}]}

    tools = Lists()
    desk = TodoDesk(tools, tmp_path / "outbox.json")
    await desk.start()
    at = (datetime.now() + timedelta(days=1)).replace(hour=18, minute=0, second=0, microsecond=0)
    desk.hold("one", 1, make_reminder("call Sam", at.isoformat(timespec="minutes"), datetime.now()))
    desk.request("one", {"stream": 1, "action": "keep", "stop": 3})
    await wait_until(lambda: len(tools.calls) == 2)
    tool, params = tools.calls[1]
    assert tool == "reminders_add" and params["list_id"] == "b" and params["title"] == "Call Sam"
    assert params["due"].startswith((at + timedelta(minutes=15)).isoformat())
    await desk.close()


async def test_a_reminder_whose_reply_was_lost_is_not_added_twice(tmp_path):
    class Lost(FakeTools):
        def __init__(self):
            super().__init__()
            self.kept = []

        async def call(self, tool, params):
            self.calls.append(tool)
            if tool == "reminders_list_lists":
                return {"lists": [{"id": "b", "default": True, "writable": True}]}
            if tool == "reminders_due":
                return {"reminders": self.kept}
            due = datetime.fromisoformat(params["due"]).astimezone(UTC).isoformat(timespec="milliseconds")
            self.kept.append({"title": params["title"], "due": due})
            raise SwitchboardError("timeout")

    tools = Lost()
    desk = TodoDesk(tools, tmp_path / "outbox.json", retry=(0.01,))
    await desk.start()
    now = datetime.now()
    desk.hold("one", 1, make_reminder("call Sam", (now + timedelta(days=2)).isoformat(), now))
    desk.request("one", {"stream": 1, "action": "keep", "stop": 2})
    await wait_until(lambda: "reminders_due" in tools.calls and json.loads(desk.path.read_text()) == [])
    assert tools.calls.count("reminders_add") == 1
    await desk.close()


async def test_one_refused_todo_does_not_hold_up_the_rest(tmp_path):
    class Picky(FakeTools):
        async def call(self, tool, params):
            self.calls.append(params["title"])
            if params["title"] == "Bad":
                raise SwitchboardError("invalid_arguments")
            return {}

    tools, notices = Picky(), []
    desk = TodoDesk(tools, tmp_path / "outbox.json", notice=lambda *a: notices.append(a), retry=(0.01,))
    await desk.start()
    for stream, title in enumerate(("Bad", "Milk", "Eggs")):
        desk.hold("one", stream, make_todo(title, "inbox", NOW))
        desk.request("one", {"stream": stream, "action": "keep", "stop": 0})
    await wait_until(lambda: tools.calls.count("Bad") > 2)
    assert tools.calls.count("Milk") == tools.calls.count("Eggs") == 1 and len(notices) == 1
    assert [item["title"] for item in json.loads(desk.path.read_text())] == ["Bad"]
    await desk.close()


async def test_a_day_that_passed_while_it_waited_is_today(tmp_path):
    tools = FakeTools(failures=1)
    desk = TodoDesk(tools, tmp_path / "outbox.json", retry=(0.01,), today=lambda: date(2026, 12, 30))
    await desk.start()
    desk.hold("one", 1, make_todo("Milk", "tomorrow", NOW))
    desk.request("one", {"stream": 1, "action": "keep", "stop": 2})
    await wait_until(lambda: len(tools.calls) == 2)
    assert tools.calls[1][1]["when"] == "today"
    await desk.close()


@pytest.mark.parametrize(
    ("reply", "taken"),
    [
        ({"status": "queued", "id": "x", "duplicate": False}, True),  # what duet_add says
        ({"status": "ok"}, True),
        ({"status": "error", "error": {"code": "scope_denied"}}, False),
        ({"status": "approval_required"}, False),
        ("nonsense", False),
    ],
)
async def test_switchboards_own_words(tmp_path, reply, taken):
    tool = tmp_path / "sb"
    tool.write_text(f"#!/bin/sh\necho '{json.dumps(reply)}'\n")
    tool.chmod(0o755)
    call = Switchboard(str(tool)).call("duet_add", {"title": "Milk"})
    if taken:
        assert await call == reply
    else:
        with pytest.raises(SwitchboardError):
            await call


async def test_going_back_before_the_card_forgets_it(desk):
    desk, tools, _ = desk
    desk.hold("one", 4, parse_todo("add milk to my list", NOW))
    desk.forget("one", 3)
    assert desk._held
    desk.forget("one", 4)
    assert not desk._held and tools.calls == []


async def test_a_todo_outlives_the_hub(tmp_path):
    path = tmp_path / "outbox.json"
    first = TodoDesk(FakeTools(failures=99), path, retry=(60,))
    await first.start()
    first.hold("one", 1, parse_todo("add milk to my list", NOW))
    await first.close()  # still on the Orb's screen when the hub stopped
    tools = FakeTools()
    second = TodoDesk(tools, path)
    await second.start()
    await wait_until(lambda: tools.calls)
    assert tools.calls[0][1]["title"] == "Milk"
    await second.close()


def event(title, start, end, **extra):
    return {
        "title": title,
        "start": start,
        "end": end,
        "all_day": False,
        "calendar_id": "c",
        **extra,
    }


def test_the_day_leaves_out_what_the_ring_cannot_show():
    now = datetime.fromisoformat("2026-12-23T12:00:00-05:00").timestamp()
    found = upcoming(
        {
            "events": [
                event("Dinner", "2026-12-23T19:00:00-05:00", "2026-12-23T21:00:00-05:00"),
                event(
                    "Café with Zoë – don’t be late",
                    "2026-12-23T11:30:00-05:00",
                    "2026-12-23T12:30:00-05:00",
                ),
                event("Over", "2026-12-23T09:00:00-05:00", "2026-12-23T10:00:00-05:00"),
                event("Far off", "2026-12-24T19:00:00-05:00", "2026-12-24T21:00:00-05:00"),
                event(
                    "Holiday",
                    "2026-12-23T00:00:00-05:00",
                    "2026-12-23T23:59:59-05:00",
                    all_day=True,
                ),
                {"title": "Broken"},
            ]
        },
        now,
    )
    assert [e["title"] for e in found] == ["Cafe with Zoe - don't be late", "Dinner"]
    assert plain("\U0001f389", 10) == ""


async def test_the_agenda_reaches_a_link_and_keeps_the_day_when_the_calendar_fails():
    now = datetime.fromisoformat("2026-12-23T12:00:00-05:00").timestamp()
    tools = FakeTools()
    tools.result = {"events": [event("Dinner", "2026-12-23T19:00:00-05:00", "2026-12-23T21:00:00-05:00")]}
    sent = []

    class FakeLink:
        async def notify(self, method, params):
            sent.append((method, params))

    agenda = Agenda(tools, clock=lambda: now, refresh=0.01)
    await agenda.start()
    await agenda.subscribe(FakeLink())
    await wait_until(lambda: len(sent) == 2)
    assert sent[0][1]["available"] is False
    assert sent[1][0] == "agenda.state" and sent[1][1]["events"][0]["title"] == "Dinner"
    tools.failures = 10**6
    await asyncio.sleep(0.05)
    assert len(sent) == 2 and "Dinner" in agenda.spoken()
    await agenda.close()
