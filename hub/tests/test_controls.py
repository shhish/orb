"""The Orb itself by voice."""

import pytest

from orb_hub.assistant import _number, parse_timer
from orb_hub.controls import SCREENS, parse_control, parse_room, understood

ROOMS = [{"id": "l", "name": "Living Room"}, {"id": "o", "name": "Office"}]


@pytest.mark.parametrize(
    ("phrase", "control"),
    [
        ("cancel the timer", ("timer_cancel", 0)),
        ("stop my timer", ("timer_cancel", 0)),
        ("pause the timer", ("timer_pause", 0)),
        ("resume timer", ("timer_resume", 0)),
        ("add five minutes", ("timer_add", 300)),
        ("add another minute", None),
        ("give me 10 more minutes", ("timer_add", 600)),
        ("add 30 seconds to the timer", ("timer_add", 30)),
        ("how long is left", ("show", SCREENS.index("timer"))),
        ("how much time is left on the timer", ("show", SCREENS.index("timer"))),
        ("show me the weather", ("show", SCREENS.index("weather"))),
        ("open the games", ("show", SCREENS.index("games"))),
        ("show my calendar", ("show", SCREENS.index("today"))),
        ("go home", ("show", SCREENS.index("clock"))),
        ("never mind", ("show", SCREENS.index("clock"))),
        ("louder", ("volume_by", 20)),
        ("turn the volume down", ("volume_by", -20)),
        ("set the volume to 60 percent", ("volume", 60)),
        ("mute", ("volume", 0)),
        ("show me how to cook rice", None),
        ("cancel my meeting", None),
        ("add milk to my list", None),
    ],
)
def test_plain_controls(phrase, control):
    assert parse_control(phrase, _number) == control


def test_rooms_by_name():
    assert parse_room("go to the office", ROOMS)["id"] == "o"
    assert parse_room("i'm in the living room", ROOMS)["id"] == "l"
    assert parse_room("go to sleep", ROOMS) is None


@pytest.mark.parametrize(
    ("line", "control"),
    [
        (("show", "Weather"), ("show", SCREENS.index("weather"))),
        (("timer_add", "300"), ("timer_add", 300)),
        (("timer_cancel", ""), ("timer_cancel", 0)),
        (("show", "netflix"), None),
        (("format_disk", ""), None),
        (("volume", "loud"), None),
    ],
)
def test_only_what_the_orb_has(line, control):
    assert understood(*line) == control


@pytest.mark.parametrize(
    ("phrase", "seconds"),
    [("set a timer for one hour", 3600), ("start a 2 hour timer", 7200), ("timer for 20 minutes", 1200)],
)
def test_longer_timers(phrase, seconds):
    assert parse_timer(phrase) == seconds
