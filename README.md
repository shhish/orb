<div align="center">

# Orb

**A small round screen on my desk.**

[![MIT](https://img.shields.io/badge/license-MIT-blue?style=flat-square)](LICENSE)
![ESP32-S3](https://img.shields.io/badge/ESP32--S3-E7352C?style=flat-square&logo=espressif&logoColor=white)
![466×466 AMOLED](https://img.shields.io/badge/466×466-round_AMOLED-black?style=flat-square)

[What it does](#what-it-does) · [How it works](#how-it-works) · [Try it](#try-it-without-a-board) · [Putting it on a board](#putting-it-on-a-board)

</div>

I wanted something like the Home app on it, and now it has games and my AI agents too.

Most of the time it's a clock with my day around the edge. I hold the button and say what I need, and it comes back as a card. Turning the edge changes whatever is on the screen. Swiping down puts it away.

<p align="center">
  <img src="docs/readme/orb-say.gif" alt="Holding the button and saying: water the plants tomorrow. A to-do card arrives, and turning the edge moves it to Saturday" width="24%">
  <img src="docs/readme/orb-light.gif" alt="Turning the edge of the clock to set the living room lights" width="24%">
  <img src="docs/readme/orb-ask.gif" alt="Claude asks whether to publish the website, and the answer is Allow" width="24%">
  <img src="docs/readme/orb-vault.gif" alt="Vault, a puzzle: turning rings until the gaps line up and the light gets out" width="24%">
</p>
<p align="center"><sub>The Orb's own code running on a Mac, with made-up data and a pretend voice.</sub></p>

## What it does

| I say or do | What happens |
| --- | --- |
| *"Water the plants tomorrow"* | A to-do. Turning the edge picks another day, and Undo forgets it |
| *"Remind me at five to call Sam"* | A reminder in Apple Reminders, which rings on every device |
| *"Set a ten-minute timer"* | It starts, and rings on the Orb |
| *"How long do I boil an egg?"* | Claude answers, on the screen and out loud |
| *"Have Codex fix the login page"* | A new session starts on my Mac |
| Turn the edge of the clock | The room's lights get brighter or dimmer |
| Tap the clock | Today: calendar, lights, weather, timer, music, my agents and the games |

When Claude or Codex needs a yes from me, the question covers the screen. If I swipe it away, it waits above the time.

<p align="center">
  <img src="docs/readme/screens.png" alt="Four screens: Today with three events and the living room light, the weather, a timer, and music with its volume around the edge" width="100%">
</p>

There are four games:

- **Vault:** turn the rings until the gaps line up. There's a new one every day.
- **Echo:** remember a tune that keeps getting longer.
- **Tether:** let go of one planet and catch the next.
- **Ward:** turn a shield to block red and let gold in.

<p align="center">
  <img src="docs/readme/games.png" alt="The four games: Vault, Echo, Tether and Ward" width="100%">
</p>

## How it works

<p align="center">
  <picture>
    <source media="(prefers-color-scheme: dark)" srcset="docs/readme/how-it-connects-dark.svg">
    <img src="docs/readme/how-it-connects-light.svg" alt="Orb talks over Wi-Fi to the Orb hub on a Mac that stays on. The hub writes down what you say and passes it on: to Claude Code and Codex, to Apple Home through HomeRelay, to the calendar, to-dos and reminders through Switchboard, and it gets the weather." width="100%">
  </picture>
</p>

The Orb draws the screen and records my voice. My Mac mini does the rest: it turns the speech into text, works out what I meant and gets it done. That part is the [hub](hub/README.md).

- **My voice stays home.** The Mac turns it into text itself. Claude only gets the words.
- **Agent questions** can only be answered by a finger on the glass.
- **On battery** the screen goes dark after a minute, and Wi-Fi goes off a little later.
- **Updates** come from the Mac over Wi-Fi. If a new one doesn't start properly, the old one comes back.

The first version used a UI library. It got stuck and felt slow, so I started over and this one draws everything itself. How it's meant to behave is written down in the [design](docs/orb3/DESIGN.md).

## Try it without a board

With a Mac and SDL2 (`brew install sdl2`):

```sh
git clone https://github.com/shhish/orb && cd orb
make -C os/host play
```

It opens in a window with made-up data. The mouse is your finger, holding Space is the big button, and Esc is the small one. It doesn't record anything; it always hears the same to-do. The games are the real ones.

## Putting it on a board

It runs on the **Waveshare ESP32-S3-Touch-AMOLED-1.75C**: a 1.75″ round touch screen, microphones, a speaker, a motion sensor and a battery.

> [!NOTE]
> I've only set this up for myself, so expect some work. You need ESP-IDF, a Mac that stays on, and your own signing key. The new software in `os/` can't join Wi-Fi or pair on its own yet, so a new board starts with the older one in `firmware/` for that.

1. [Build and flash `firmware/`](docs/building.md), then use the [hub](hub/README.md) to give it your Wi-Fi and pair it.
2. [Build and flash `os/`](os/README.md) over it. It keeps the Wi-Fi and the pairing.

Lights need [HomeRelay](https://github.com/shhish/HomeRelay). The calendar and reminders need [Switchboard](https://github.com/shhish/switchboard). To-dos go to an app of mine that isn't public. Without them, those parts stay off.

<details>
<summary><b>What's where</b></summary>

| Folder | What's in it |
| --- | --- |
| [`os/`](os/README.md) | What runs on my Orb now: the renderer, the screens, the games, power and updates |
| [`hub/`](hub/README.md) | The part on the Mac, in Python |
| [`firmware/`](docs/building.md) | The version before, built on LVGL. `make emu` opens it in a window |
| [`docs/protocol.md`](docs/protocol.md) | What the Orb and the Mac say to each other |
| [`docs/hig.md`](docs/hig.md) | Apple's design guidelines, worked out for a small round screen |

`make -C os/host check` runs every screen and lets bots play the games. `make -C os/host film` records the clips above.
</details>

## Related projects

- **[HomeRelay](https://github.com/shhish/HomeRelay)**: how it gets to Apple Home.
- **[Switchboard](https://github.com/shhish/switchboard)**: how it gets to my calendar and reminders.

My own code is [MIT](LICENSE). Dependencies and fonts keep their own licenses, in [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md). One of them, `esp_new_jpeg`, may only be used on Espressif chips.
