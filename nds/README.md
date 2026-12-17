# PictoCard for Nintendo DS / DSi

Send a PictoCard by email, or a letter to a Wii Message Board, from a DS, DS Lite, DSi or 3DS running DS mode (flashcart or DSi homebrew). It talks to the same [pictocard.net](https://pictocard.net) API as the other clients and has the same form: recipient, name, font, colour, background, letterhead, a picture and a message, with a live preview on the top screen.

Built with [BlocksDS](https://blocksds.skylyrac.net/) (ARM9 + DSWiFi on the ARM7), TLS from Mbed TLS with the ISRG Root X1 certificate built in.

## Status

Built and tested in the [melonDS](https://melonds.kuribo64.net/) emulator against a mock server and, for meta and previews only, against the real server. **Not tested on real hardware yet.**

## Wi-Fi

| Console / mode | Networks it can join |
| --- | --- |
| DS, DS Lite, DSi in DS mode | open or WEP only |
| DSi in DSi mode | WPA2 as well (this build does not set the DSi header yet) |

Most modern routers no longer offer WEP. An open guest network, or a spare router set to WEP, is the usual workaround.

## Controls

| Where | Key | Does |
| --- | --- | --- |
| Everywhere | Touch | Tap and drag, like the other clients |
| Form | D-pad up/down, A | Move between fields, open one |
| Form | START | Review the card |
| Form | SELECT | Switch between light and dark |
| Picker, file list | B | Back |
| Keyboard | START / X / B / Y | OK / cancel / backspace / shift |
| Doodle | D-pad | Colour (left/right) and pen size (up/down) |
| Doodle | Y / L / START / B | Change tool / undo / finish / cancel |
| Review | A / L, R / X | Send / change letter page / switch card and letter |

The doodle canvas is 400x232, the same as the 3DS client, with a pen, a fill tool, an eraser, undo (three steps) and clear.

## Sending

1. Fill in the form. The preview on the top screen updates a couple of seconds after the last change.
2. Review, then Send. The server asks for a small proof of work, which the DS solves itself; expect about 20 seconds on average, with a progress bar.
3. For email the server mails a six-digit code to your address, which you type in to confirm. Wii letters are sent straight away.
4. "Ask PictoCard to add that Wii" sends the friend request that Wii letters need the first time.

The Wii Number is checked locally (16 digits and the checksum), as is the email address and the message length.

## Settings

`fat:/PictoCard/settings.txt` on the SD card, written whenever the name, email, Wii Number or theme change:

```
server=https://pictocard.net
name=...
email=...
wii=...
theme=light
```

`server` is optional and overrides the default server.

## Updates

The update prompt is [libdsupdate](https://github.com/quatric/libdsupdate), a submodule in `libdsupdate/` (`git submodule update --init`). When the Wi-Fi is up the app asks GitHub for the newest release (one secure connection to api.github.com, a few seconds) and, if it is newer than the running version, shows a notice with where to get it; tap to carry on. The answer is kept in `fat:/PictoCard/update.txt` so the DS only goes online for it once a day; without a card it asks every launch. No network or no answer just means no notice.

## Pictures

Choose **Browse the SD card** to pick a `.jpg`, `.png` or `.bmp` (up to 1.5 MB, 400,000 pixels once decoded; progressive JPEG and PNG are held to lower limits). It is scaled down and re-encoded as a JPEG on the DS, which takes a while because the DS has no floating point unit. There is no camera and no Mii on the DS.

## Differences from the 3DS client

- No camera, no Mii, no expressions.
- A smaller doodle preview and a picture size limit, because the DS has 4 MB of RAM.
- Network calls block (the DS has no threads), so the screen shows a notice before each step.

## Building

You need [BlocksDS](https://blocksds.skylyrac.net/docs/setup/) (tested with 2.0.2).

```
export BLOCKSDS=/opt/wonderful/thirdparty/blocksds/core
export BLOCKSDSEXT=/opt/wonderful/thirdparty/blocksds/external
export WONDERFUL_TOOLCHAIN=/opt/wonderful
make            # PictoCard.nds
```

`make DEFINES='-DDEFAULT_SERVER=\"http://192.168.0.10:8766\"'` points a build at another server. Version comes from `VERSION`.

## Testing

`tools/mock_server.py` is a standard-library server that implements `meta`, `preview`, `challenge`, `send`, `verify` (code `123456`) and `wii-friend`, checks the proof of work, and logs every request. It never sends anything.

```
DIFFICULTY=15 python3 tools/mock_server.py      # port 8766
```

Then build a self-testing ROM aimed at your machine's LAN address and run it in melonDS with its network set to direct mode:

| Flag | Does |
| --- | --- |
| `-DAUTOTEST` | Scripted run: email, doodle, review, proof of work, verify, done, then the light theme |
| `-DAUTOTEST -DSCENARIO_B` | Wii letter: Wii Number, friend request, letterhead, a picture from the SD card, both pages, send |
| `-DAUTOTEST -DSCENARIO_LIVE` | Previews only, for the real server (sends nothing) |
| `-DAUTOTEST -DAUTOTEST_UPDATE -DSCENARIO_UPDATE -DAPP_VERSION=\\"1.0.0\\"` | The update prompt, against GitHub |
| `-DPOWBENCH` | Proof-of-work benchmark |

A scripted run saves screenshots to `fat:/shots/*.bmp`, so melonDS needs a DLDI SD image (a FAT32 image with a `PictoCard` folder) enabled.

## Known gaps

- No real hardware test.
- Proof of work takes about 18 seconds on average at the server's difficulty of 18 bits (measured in melonDS at about 14,000 hashes a second).
- melonDS's emulated network sometimes stalls a request for tens of seconds right after boot; this is the emulator, not the client.
