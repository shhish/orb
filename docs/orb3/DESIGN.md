# Orb 3: say it, see it, turn it

This is the map every screen follows. `os/host/sim.c` checks it; change it here
first. Apple's guidance adapted to this display is in `docs/hig.md`.

## What it is

The Orb is where you say things so you can stop holding them. At rest it is a
clock with your day on its rim. Hold the button, speak, and what you said comes
back as one card. Turn the rim to adjust the card. Swipe down and it is gone.

It used to open on the room's lights, as a remote. A percentage of lamp
brightness is not worth walking over for, so that is now one turn of the rim.

## The ring

120 ticks around the rim are the one instrument every screen plays, and the
only thing drawn there. `ring_target` in `shell.c` decides what they are; a
screen never draws its own rim. Between screens the ticks move, they don't cut.

| Screen | The ring |
| --- | --- |
| Clock | 12 hours, a raised point at now, events in their calendar's colour |
| Turning a light, volume or the timer dial | a level on 270 degrees, open at the bottom |
| Listening | your voice, newest at the bottom, running up both sides |
| Working | one light going round |
| A to-do | a wave as it lands, then the days as stops |
| Timer | the time left |
| A long list | where you are, on the right |

## Four gestures, the same everywhere

1. **Hold the big button: talk.** Let go to send.
2. **Turn the rim: adjust what is on screen.** On the clock that is the room's
   light, which shows only while you turn it. In a list it scrolls.
3. **Tap: act on what you tap.** On the clock, Today.
4. **Swipe down: put it away.** Swipe right and the small button do the same.
   Swiping up on the clock brings Today up, so down sends it back.

The big button, tapped, goes to the clock from anywhere.

## Cards

What you said becomes the thing itself, not a sentence about it.

- **To-do:** its words, its day with the next ones named either side, Undo.
  The rim or a tap moves the day. It is saved when
  it leaves the screen, so Undo leaves no trace; from then on an outbox on the
  Mac keeps it until Duet has it.
- **Timer:** the running timer. It rings even when the Orb is muted.
- **Reminder:** the same card as a to-do, with times for days. It goes to Apple
  Reminders, which rings on every device.
- **Several at once:** all of them happen; the last to-do is the card.
- **Answer:** the words, spoken, gone once read.
- **An agent's question** covers the screen; set aside, it waits above the time.

## Look

- True black. White for content, one grey for what is secondary. Colour only
  means something: a calendar, a lamp's warmth, a timer, done.
- Inter Regular and Medium, Semibold for headlines, never Light. Large numerals
  are set tight.
- Glass is for controls only, and few: what is glass can be pressed.
- Icons are Framework7's, drawn to SF Symbols' shapes and weights. Apple
  licenses SF Symbols and San Francisco for its own platforms only.
- Always On is the clock, dimmer, in the same place.

## At rest

- On its cable the Orb is Always On and always connected.
- On battery it dims after 20 seconds, goes dark after a minute, and two minutes
  later turns Wi-Fi off. It checks in every twelve minutes, so a question can
  wait that long to light it.
- Woken, it records at once and sends when the link is back, about 4 s later.
- Below 3.25 V it turns itself off, before a flat cell becomes a damaged one.

## Play

Four games, each for a different mood, reached from Today. Each has bronze,
silver and gold to aim for, and the ring shows how close the last round came.

- **Vault**, to think: turn nested rings, each dragging others, until every gap
  lines up and the light gets out. One new puzzle a day, then endless levels,
  the same for everyone. No move can lose it.
- **Echo**, to remember: a tune of four notes that grows. From five notes the
  wheel turns before you play, so colours matter and places don't.
- **Tether**, to time: let go of one orbit and catch the next.
- **Ward**, to react: turn the shield, block red, let gold in.

A game stays only if skill shows: in `make -C os/host games`, a good player must
beat a new one by a quarter and an expert a good one by as much again, and no
round may drag. Drift, the tilt game, scored the same for both and was removed.
