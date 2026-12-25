"""Everything on the Orb's screen, by voice: its timer, its screens, its volume, its room."""

import re

SCREENS = ("clock", "today", "weather", "timer", "lights", "rooms", "games")
ACTIONS = ("timer_cancel", "timer_pause", "timer_resume", "timer_add", "show", "volume", "volume_by")
_WORDS = {"home": "clock", "time": "clock", "calendar": "today", "agenda": "today", "day": "today", "play": "games"}
_TIMER = r"(?:the |my |that )?(?:timer|alarm)"
_RULES = (
    (rf"(?:cancel|stop|end|clear|delete|turn off) {_TIMER}", ("timer_cancel", 0)),
    (rf"(?:pause|hold) {_TIMER}", ("timer_pause", 0)),
    (rf"(?:resume|continue|unpause|restart|start) {_TIMER}(?: again)?", ("timer_resume", 0)),
    (
        rf"how (?:long|much(?: time)?) (?:is |do i have )?left(?: (?:on|for) {_TIMER})?",
        ("show", SCREENS.index("timer")),
    ),
    (r"louder|volume up|speak up|turn (?:it|the volume|yourself) up", ("volume_by", 20)),
    (r"quieter|softer|volume down|turn (?:it|the volume|yourself) down", ("volume_by", -20)),
    (r"mute|be quiet|volume off", ("volume", 0)),
    (r"unmute", ("volume", 45)),
    (r"go (?:home|back)|never ?mind|close(?: (?:that|this|it))?", ("show", SCREENS.index("clock"))),
)
_SHOW = re.compile(
    r"(?:show|open|go to|bring up)(?: me)? (?:the |my )?(clock|time|home|today|day|calendar|agenda|weather|timer|lights|rooms|"
    r"games|play)(?: screen)?"
)
_VOLUME = re.compile(r"(?:set |turn )?(?:the |your )?volume (?:to )?(\d{1,3})(?: ?%| percent)?")
_ADD = re.compile(rf"(?:add|give me) (?:another )?(\w+)(?: more)? (minutes?|seconds?)(?: (?:to|on) {_TIMER})?")
_ROOM = re.compile(r"(?:go to|switch to|move to|change to|i(?:'m| am) in) (?:the )?(.+?)(?: room)?")


def parse_control(text, number):
    """(action, value) for a plain sentence, already lower case, else None."""
    for pattern, control in _RULES:
        if re.fullmatch(pattern, text):
            return control
    if match := _SHOW.fullmatch(text):
        return "show", SCREENS.index(_WORDS.get(match[1], match[1]))
    if match := _VOLUME.fullmatch(text):
        return "volume", min(100, int(match[1]))
    if (match := _ADD.fullmatch(text)) and (count := number(match[1])):
        return "timer_add", count * (60 if match[2].startswith("minute") else 1)
    return None


def understood(action, value):
    """The model's DO| line as a control, or None when it names nothing the Orb has."""
    action, value = action.casefold(), value.casefold()
    if action == "show":
        screen = _WORDS.get(value, value)
        return ("show", SCREENS.index(screen)) if screen in SCREENS else None
    if action not in ACTIONS:
        return None
    try:
        return action, max(-86400, min(86400, int(value or 0)))
    except ValueError:
        return None


def parse_room(text, rooms):
    """The Orb room a sentence moves it to."""
    if match := _ROOM.fullmatch(text):
        wanted = {match[1], f"{match[1]} room"}
        return next((room for room in rooms if room["name"].casefold() in wanted), None)
    return None


def spoken(action, value):
    if action == "volume":
        return f"Volume {value}%" if value else "Muted"
    return "Louder" if value > 0 else "Quieter"
