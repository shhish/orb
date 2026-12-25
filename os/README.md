# Orb 2

The rewrite. `os/` is new code; `firmware/` is the previous LVGL build, kept for
the board drivers, link and OTA that Orb 2 takes over one at a time.

| Path | What |
| --- | --- |
| `gfx/` | The renderer: display list, band rasteriser, glass. Portable C. |
| `devlink/` | USB screenshots and injected touch, for development. |
| `shell/` | Clock, cards, Today, details, questions and the ring; draws `world_t` (`world.h`). The map is `docs/orb3/DESIGN.md`. |
| `link/` | The hub protocol client (`docs/protocol.md`), using the stored pairing. |
| `sound/` | The chime, alarm, game effects and microphone; the codec opens only while used. |
| `games/` | Vault, Echo, Tether and Ward. `make -C host games` plays them with bots. |
| `power/` | Light sleep while dark on battery. |
| `ota/` | Signed updates from the hub, with rollback. |
| `net/` | Stored Wi-Fi and SNTP. |
| `present/` | Gets a frame onto the panel: changed bands only, both cores. |
| `device/` | The board app: input, power and dimming around the shell. |
| `bench/` | Board app that measures the renderer. |
| `demo/` | Scenes shared by the bench and the Mac harness. |
| `host/` | On the Mac: `make -C os/host play` opens Orb in a window, `shots` renders frames to PNG, `film` records the README's clips. |

## Loop

```bash
make -C os/host shots          # pixels on the Mac, with sanitizers
os/orb flash bench             # build and flash the board on USB
                               # the device app is signed first (release key, Keychain)
os/orb bench 30                # frame timings
os/orb shot out.png -- "scene glass" "swipe 233 330 233 130"
os/orb logs 10
```

Without a cable, over Wi-Fi through the hub (a dev-channel Orb):

```bash
os/orb release "what changed"   # bump the version, build, sign, offer; the Orb installs it at once
orb-hub dev <device> shot out.png
orb-hub dev <device> tap 233 233          # also swipe, hold, press pwr|boot, wake, heap
tail -f ~/Library/Logs/orb-hub/devices/<device>.log   # its console, a line at a time
```

A release that cannot say hello within 60 s rolls back by itself. The hub holds
back only the exact build that failed, so a later build always installs.

`os/orb shot` redraws the frame the board is showing, so it is pixel-exact; it
cannot show panel effects (tint, tearing, brightness).

## Safety

The board talks to the live hub. Approvals answered on it are real, so the
board app sends an answer only when the finger on the glass is real: injected
touches (`os/orb send "tap …"`) never answer a card. Keep it that way.

The hub offers OTA updates only above the device's version; Orb 2 reports
`9.0.0-orb2`, so the old firmware is never pushed over it.

## Rules

- Frame budget: 16.7 ms. Measure on the board; Mac timings mean nothing.
  `os/orb build bench -- -DGFX_PROFILE=1` splits render time by primitive.
- Draw into internal RAM only. PSRAM fills are about 50 times slower.
- The screen loop never blocks: radio queries, power reads and printing live in
  the housekeeping task (`device/main/main.c`). Watch `STALL` lines.
- One panel owner at a time: brightness and sleep commands go through the presenter.
- Builds take the `build` slot in `sim-lease` (the Mac also runs live services).
