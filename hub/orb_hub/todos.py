"""To-dos said to the Orb: what was meant, and getting it to Duet. One with a
clock time goes to Apple Reminders, which can ring.

A to-do is held while its card is on the Orb, so the rim can move it and Undo
leaves no trace. Once let go it is written to an outbox on disk before Duet is
asked, and stays there until Duet has it: a to-do said is never lost.
"""

import asyncio
import contextlib
import json
import logging
import os
import re
import tempfile
import uuid
from dataclasses import dataclass, replace
from datetime import date, datetime, timedelta

from orb_hub.agenda import plain
from orb_hub.envelope import LinkError
from orb_hub.lifecycle import LifecycleSupervisor
from orb_hub.switchboard import SwitchboardError

log = logging.getLogger(__name__)

HOLD_SECONDS = 30  # the Orb lets go after 6 s; this is for an Orb that went away
RETRY_SECONDS = (5, 30, 300)
_DAYS = ("monday", "tuesday", "wednesday", "thursday", "friday", "saturday", "sunday")
_TITLE = 140
_STOPS = {"inbox": 0, "today": 1, "tomorrow": 2, "later": 4}
_NUMBER = "one|two|three|four|five|six|seven|eight|nine|ten|eleven|twelve|fifteen|twenty|thirty|forty|fifty"
_WHEN = r"today|tonight|tomorrow|later|(?:on |this |next )?(?:" + "|".join(_DAYS) + r")"
# Only sentences with one reading are taken here, at once. Everything looser,
# and whatever the recogniser half heard, is the model's to understand.
_LEAD = re.compile(
    r"^(?:(?:hey|ok|okay|please|can you|could you)[, ]+)*"
    r"(?:"
    r"remind me (?P<remind>(?:(?:" + _WHEN + r")[, ]+)?(?:to|about|that) .+)"
    r"|(?:add|put) (?P<listed>.+?) (?:to|on|in) (?:my |the )?(?:to[- ]?do list|to[- ]?dos?|task list|tasks|list|duet|inbox)"
    r"(?P<tail>(?: for)? (?:today|tomorrow|tonight|later|(?:on |this |next )?(?:" + "|".join(_DAYS) + r")))?"
    r"|(?:i (?:need|have) to|don'?t let me forget to) (?!know\b|understand\b|ask you\b|find out\b)(?P<need>.+)"
    r")$",
    re.IGNORECASE,
)
_LAST = re.compile(rf"[, ]+(?:for )?(?P<when>{_WHEN})$", re.IGNORECASE)
_FIRST = re.compile(rf"^(?P<when>{_WHEN})[, ]+", re.IGNORECASE)
_LOOSE = re.compile(
    r"\bevery\b|\b\d+(?:st|nd|rd|th)\b|\bmay \d|"
    r"\b(?:at|in|by|before|after|around|about|past) (?:\d|an? |half|noon|midnight|the \w+ing\b|(?:" + _NUMBER + r")\b)|"
    r"\b(?:quarter|minutes?|hours?|week|weekend|month|morning|afternoon|evening|"
    r"january|february|april|june|july|august|september|october|november|december|o'clock|\d(?:am|pm|:\d\d))\b",
    re.IGNORECASE,
)


@dataclass(frozen=True)
class Todo:
    title: str
    stop: int
    stops: tuple[tuple[str, str], ...]  # the name on the ring, and Duet's `when` or the time due
    list: str = "Duet"

    def params(self):
        return {
            "title": plain(self.title, _TITLE),
            "list": self.list,
            "stop": self.stop,
            "stops": [name for name, _ in self.stops],
        }


def make_todo(title, when, now):
    """`when`: inbox, today, tomorrow, later, a weekday, or a date."""
    title = re.sub(r"^to ", "", title.strip(), flags=re.IGNORECASE)
    if not any(char.isalnum() for char in title):
        return None
    title = title[0].upper() + title[1:]
    title = title if len(title) <= _TITLE else title[: _TITLE - 3].rsplit(" ", 1)[0] + "..."
    today = now.date()
    day = None
    if when in _DAYS:
        day = today + timedelta(days=(_DAYS.index(when) - today.weekday()) % 7 or 7)
    elif when not in _STOPS:
        try:
            day = date.fromisoformat(when)
        except ValueError:
            when = "inbox"
        else:
            if day < today:  # a spoken date is the next one, whatever year was filled in
                with contextlib.suppress(ValueError):
                    day = day.replace(year=today.year + (day.replace(year=today.year) < today))
            ahead = (day - today).days
            when = "today" if ahead == 0 else "tomorrow" if ahead == 1 else "inbox" if ahead < 0 else when
            day = day if ahead > 1 else None
    if day is None:  # nothing was named: the weekend, or Monday when that is already here
        day = today + timedelta(days=(5 - today.weekday()) % 7 or 7)
        if (day - today).days < 2 or today.weekday() == 5:
            day = today + timedelta(days=7 - today.weekday())
    name = f"{day:%A}" if (day - today).days <= 7 else f"{day:%b} {day.day}"
    tomorrow = (today + timedelta(days=1)).isoformat()
    stops = (
        ("Inbox", "inbox"),
        ("Today", "today"),
        ("Tomorrow", tomorrow),
        (name, day.isoformat()),
        ("Later", "later"),
    )
    return Todo(title, _STOPS.get(when, 3), stops)


def _soonest(now):
    """The first whole minute a reminder can still ring at."""
    return (now + timedelta(seconds=90)).replace(second=0, microsecond=0)


def make_reminder(title, at, now):
    """At a clock time: the ring moves it a quarter of an hour at a time."""
    todo = make_todo(title, "inbox", now)
    try:
        due = datetime.fromisoformat(at).replace(second=0, microsecond=0, tzinfo=None)
    except ValueError:
        return None
    now = now.replace(tzinfo=None)
    if todo is None or due < now - timedelta(days=1) or due > now + timedelta(days=370):
        return None
    if due < now - timedelta(minutes=2):
        due += timedelta(days=1)  # "at 6" said at 7 means the next one
    soon = _soonest(now)
    due = max(due, soon)  # "in a minute": it has to be still ahead once the card is put away

    def name(time):
        clock = f"{time.hour % 12 or 12}:{time:%M %p}"
        ahead = (time.date() - now.date()).days
        day = "" if ahead == 0 else f"{time:%a} " if ahead < 7 else f"{time:%b} {time.day} "
        return day + clock

    times = [due + timedelta(minutes=15 * step) for step in (-2, -1, 0, 1, 2)]
    times = [time for time in times if time >= soon]
    stops = tuple((name(time), time.astimezone().isoformat()) for time in times)
    return Todo(todo.title, times.index(due), stops, "Reminders")


_HOURS = ("twelve", "one", "two", "three", "four", "five", "six", "seven", "eight", "nine", "ten", "eleven")
_COUNTS = {**{word: n for n, word in enumerate(_HOURS) if n}, "a": 1, "an": 1, "twelve": 12, "fifteen": 15}
_COUNTS |= {"twenty": 20, "thirty": 30, "forty": 40, "forty-five": 45, "forty five": 45, "fifty": 50}
_HOUR = r"\d{1,2}|" + "|".join(_HOURS)
_PART = r"morning|afternoon|evening|night"
_DAY = r"(?:on |this |next )?(?:" + "|".join(_DAYS) + r")|today|tomorrow"
_ASKED = re.compile(r"^(?:(?:hey|ok|okay|please|can you|could you|and)[, ]+)*remind me[, ]+(.+)$", re.IGNORECASE)
_CLOCK = re.compile(
    rf"\b(?:at|by) (?:(?P<past>quarter|half) past )?(?P<hour>{_HOUR}|noon|midnight)\b"
    # "at five to six" is another time altogether: not this one's to read.
    rf"(?! to (?:{_HOUR})\b)(?![:.]\d(?!\d))(?:[:. ](?P<minute>[0-5]\d|fifteen|thirty|forty[- ]five)\b)?"
    r"(?: o'?clock)?(?: ?(?P<half>[ap])\.?m\b\.?)?",
    re.IGNORECASE,
)
_AFTER = re.compile(
    rf"\bin (?:(?P<some>half an|\d{{1,3}}|{'|'.join(sorted(_COUNTS, key=len, reverse=True))}) )(?P<unit>minute|hour)s?\b(?! and\b)",
    re.IGNORECASE,
)
_NAMED = re.compile(
    rf"(?:^|[, ]+)(?:(?P<day>{_DAY})(?: (?P<part>{_PART}))?|in the (?P<the>{_PART})|this (?P<this>{_PART})|(?P<night>tonight))\b",
    re.IGNORECASE,
)


def _hour(hour, minute, half, part, now, dated):
    """The hour of the day that was meant by a bare one: when in doubt, waking hours."""
    if half or part:
        late = half == "p" if half else part != "morning"
        return hour % 12 + 12 * late if hour <= 12 else hour
    if hour > 12 or hour == 0:
        return hour
    soon = (hour % 12 - now.hour) % 24
    if not dated and 0 <= soon <= 2 and (soon or minute > now.minute):
        return hour % 12  # said in the small hours, about the small hours
    if not dated and 7 <= hour <= 11:
        return hour if now.hour < hour or now.hour >= hour + 12 else hour + 12
    return hour if 7 <= hour <= 12 else hour + 12


def parse_reminder(text, now):
    """`remind me ... at a time` in its common forms, worked out here: a model gets the clock wrong now and then."""
    asked = _ASKED.match(text)
    if asked is None:
        return None
    rest = asked[1]
    if after := _AFTER.search(rest):
        some = after["some"].casefold()
        count = 0.5 if some == "half an" else _COUNTS.get(some) or int(some)
        due = now + timedelta(minutes=count * (60 if after["unit"].casefold() == "hour" else 1), seconds=30)
        rest = rest[: after.start()] + rest[after.end() :]
    elif clock := _CLOCK.search(rest):
        rest = rest[: clock.start()] + rest[clock.end() :]
        day = part = None
        if named := _NAMED.search(rest):
            rest = rest[: named.start()] + " " + rest[named.end() :]
            day = (named["day"] or "").casefold().split()[-1:]
            day = day[0] if day else None
            part = (named["part"] or named["the"] or named["this"] or (named["night"] and "night") or "").casefold()
        hour, minute = clock["hour"].casefold(), (clock["minute"] or "0").casefold()
        minute = _COUNTS[minute] if minute in _COUNTS else int(minute)
        minute = {"quarter": 15, "half": 30}.get((clock["past"] or "").casefold(), minute)
        ahead = {"tomorrow": 1}.get(day, 0)
        if day in _DAYS:
            ahead = (_DAYS.index(day) - now.weekday()) % 7 or 7
        if hour in {"noon", "midnight"}:
            ahead += hour == "midnight"
            hour = 12 if hour == "noon" else 0
        else:
            hour = _HOURS.index(hour) or 12 if hour in _HOURS else int(hour)
            if part == "night" and not clock["half"] and (hour == 12 or hour < 5):
                return None  # past midnight: which day that is, the model works out
            hour = _hour(hour, minute, (clock["half"] or "").casefold(), part, now, bool(ahead or part))
        if hour > 23:
            return None
        due = now.replace(hour=hour, minute=minute, second=0, microsecond=0) + timedelta(days=ahead)
    else:
        return None
    what = re.match(r"^(?:to|about|that) (.+)$", " ".join(rest.split()).strip(" ,"), re.IGNORECASE)
    if what is None or _LOOSE.search(what[1]) or _NAMED.search(what[1]):
        return None  # more was said about when: the model's
    return make_reminder(what[1], due.replace(tzinfo=None).isoformat(), now)


def parse_todo(text, now):
    text = " ".join(text.replace("\u2019", "'").split()).strip().rstrip(".!?")
    text = re.sub(r"[, ]+please$", "", text, flags=re.IGNORECASE)
    if reminder := parse_reminder(text, now):
        return reminder
    match = _LEAD.match(text)
    if match is None or _LOOSE.search(text):
        return None
    body = next(match[name] for name in ("remind", "listed", "need") if match[name])
    if match["tail"]:
        body += re.sub(r"^ for", "", match["tail"], flags=re.IGNORECASE)
    when = "inbox"
    for pattern in (_LAST, _FIRST):
        if when == "inbox" and (found := pattern.search(body)):
            when = found["when"].casefold().split()[-1].replace("tonight", "today")
            body = (body[: found.start()] + body[found.end() :]).strip()
    return make_todo(re.sub(r"^(?:to|about|that)(?: |$)", "", body.strip(" ,:"), flags=re.IGNORECASE), when, now)


_REMEMBER = re.compile(r"\b(?:add|put|note|remember|remind|forget|to[- ]?dos?|task|list|buy|pick up)\b", re.IGNORECASE)
_QUESTION = re.compile(r"^(?:what|when|where|who|why|how|is|are|do|does|did|which)\b|\?$", re.IGNORECASE)


def salvage_todo(text, now):
    """When the model is away: what sounds like something to remember, in the owner's own words."""
    text = " ".join(text.split()).strip().rstrip(".!")
    return make_todo(text, "inbox", now) if _REMEMBER.search(text) and not _QUESTION.search(text) else None


@dataclass
class _Held:
    stream: int
    todo: Todo
    timer: asyncio.TimerHandle | None = None


class TodoDesk:
    """One held to-do per Orb, and the outbox behind it."""

    def __init__(self, switchboard, path, *, notice=lambda *_: None, retry=RETRY_SECONDS, today=date.today):
        self.today = today
        self.switchboard = switchboard
        self.path = path
        self.notice = notice
        self.retry = retry
        self.supervisor = LifecycleSupervisor("todos")
        self._held = {}
        self._outbox = []
        self._wake = asyncio.Event()

    async def start(self):
        try:
            saved = await asyncio.to_thread(self.path.read_text)
            self._outbox = [item for item in json.loads(saved) if isinstance(item, dict) and item.get("title")]
        except FileNotFoundError:
            pass
        except (OSError, ValueError):
            log.warning("the to-do outbox could not be read")
        self._wake.set()
        self.supervisor.run(self._deliver, name="orb-todo-outbox")

    async def close(self):
        for device in tuple(self._held):
            self._keep(device)
        await self.supervisor.stop()

    def hold(self, device, stream, todo):
        self._keep(device)
        self._held[device] = _Held(stream, todo)
        self._restart(device)

    def request(self, device, params):
        held = self._held.get(device)
        if held is None or params.get("stream") != held.stream:
            raise LinkError("not_found", "That to-do has already gone")
        action, stop = params.get("action"), params.get("stop")
        if type(stop) is not int or not 0 <= stop < len(held.todo.stops) or action not in {"move", "undo", "keep"}:
            raise LinkError("bad_request", "Bad to-do change")
        if action == "undo":
            held.timer.cancel()
            del self._held[device]
            return {}
        held.todo = replace(held.todo, stop=stop)
        if action == "keep":
            self._keep(device)
        else:
            self._restart(device)
        return {}

    def forget(self, device, stream):
        """The owner went back before the card was up: it was never seen, so it is not kept."""
        held = self._held.get(device)
        if held is not None and held.stream == stream:
            held.timer.cancel()
            del self._held[device]

    def keep_all(self, device, todos):
        """Said together with the one on the card: straight to the outbox."""
        for todo in todos:
            self._post(device, todo)

    def _restart(self, device):
        held = self._held[device]
        if held.timer:
            held.timer.cancel()
        held.timer = asyncio.get_running_loop().call_later(HOLD_SECONDS, self._keep, device)

    def _keep(self, device):
        held = self._held.pop(device, None)
        if held is None:
            return
        held.timer.cancel()
        self._post(device, held.todo)

    def _post(self, device, todo):
        self._outbox.append(
            {
                "id": uuid.uuid4().hex,
                "device": device,
                "title": todo.title,
                "when": todo.stops[todo.stop][1],
                "list": todo.list,
            }
        )
        self._save()
        self._wake.set()

    def _save(self):
        descriptor, name = tempfile.mkstemp(dir=self.path.parent, prefix=".todos-")
        try:
            with os.fdopen(descriptor, "w") as out:
                json.dump(self._outbox, out)
                out.flush()
                os.fsync(out.fileno())
            os.replace(name, self.path)
        except BaseException:
            with contextlib.suppress(FileNotFoundError):
                os.unlink(name)
            raise

    def _when(self, item):
        """A day that passed while it waited is today: Duet refuses the past. A time that passed rings now."""
        when = item.get("when") or "inbox"
        if item.get("list") == "Reminders":
            now = datetime.now().astimezone()
            return max(
                datetime.fromisoformat(when), now.replace(second=0, microsecond=0) + timedelta(minutes=1)
            ).isoformat()
        try:
            return "today" if date.fromisoformat(when) < self.today() else when
        except ValueError:
            return when

    async def _send(self, item):
        if item.get("list") != "Reminders":
            await self.switchboard.call("duet_add", {"title": item["title"], "when": self._when(item)})
            return
        lists = (await self.switchboard.call("reminders_list_lists", {})).get("lists", ())
        chosen = next((entry for entry in lists if entry.get("default") and entry.get("writable")), None)
        if chosen is None:
            raise SwitchboardError("no_default_list")
        if item.get("sent") and await self._arrived(item):
            return
        item["sent"] = self._when(item)
        self._save()  # before asking: a reply that is lost must not make it ring twice
        await self.switchboard.call(
            "reminders_add", {"list_id": chosen["id"], "title": item["title"], "due": item["sent"]}
        )

    async def _arrived(self, item):
        """Whether an earlier try got there and only its reply was lost."""
        sent = datetime.fromisoformat(item["sent"])
        found = (await self.switchboard.call("reminders_due", {"days": 31})).get("reminders", ())
        return any(
            entry.get("title") == item["title"]
            and "T" in (due := entry.get("due") or "")
            and abs(datetime.fromisoformat(due) - sent) < timedelta(minutes=1)
            for entry in found
        )

    async def _deliver(self):
        failures = 0
        while True:
            self._wake.clear()
            waiting = False
            for item in tuple(self._outbox):  # one that is refused does not hold up the rest
                try:
                    await self._send(item)
                except SwitchboardError as exc:
                    waiting = True
                    if not item.get("told"):
                        item["told"] = True
                        where = item.get("list", "Duet")
                        log.warning("%s did not take a to-do (%s); it waits in the outbox", where, exc)
                        self.notice(item.get("device"), f"Not in {where} yet")
                    continue
                self._outbox.remove(item)
                self._save()
            pause = self.retry[min(failures, len(self.retry) - 1)] if waiting else None
            failures = failures + 1 if waiting else 0
            with contextlib.suppress(TimeoutError):
                async with asyncio.timeout(pause):
                    await self._wake.wait()
