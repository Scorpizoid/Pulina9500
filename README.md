# Pulina9500

**Pulina, the chat app for [#pulina](https://www.pulina.fi), on the Nokia 9500 / 9300 Communicator** (Series 80 v2.0, Symbian 7.0s, 2004).

This is a port of [pulina-app](https://github.com/pulinairc/pulina-app) by Rolle Laukkarinen. This fork holds only the phone version. The original app is in the upstream repository, and this repository keeps its history.

The phone talks IRC to QuakeNet itself, with no PC or bridge in between. It uses Pulina's colours and Finnish. It has Pulina's grouped chat, replies, reactions and emoji, plus #pulina's history from chat.pulina.fi over a TLS 1.2 stack of its own.

Port: Sami Vuori, written together with Claude (Anthropic).

## What it does

- **In without setup.** It shows #pulina's rules, asks for a nick and joins #pulina on irc.quakenet.org:6667.
- **Grouped chat.** One nick per run of lines, with a 5-minute gap, as in Pulina.
- **Replies and reactions.** "nick: text" quotes the line it answers. "nick: 👍" goes under that nick's last line, and Reagoi opens a 10-emoji palette.
- **Emoji.** 171 Twemoji pictures, shrunk on the phone to the font's height. Emoticons such as `:D` and `<3` become emoji when sent.
- **Highlights.** Whole-word mentions of your nick are copied to the Highlightit buffer.
- **Pulina's Finnish.** Joins and parts are summed up in one row: "kaisla ja otso liittyivät".
- **Private chats, Q sign-in and Pulina's commands.** It has /me, /msg, /query, /topic, /whois, /kick, /ban and the rest.
- **History.** When the link comes up it fetches the newest 300 lines from chat.pulina.fi, or after a break only what came since. They are merged the way pulina-app's `backlog.rs` does it.
- **Its own small font.** You can step through the sizes the phone really has.
- **pulina.fi's colours.** Night blue and neon green, in a light or a dark theme.

## Install

1. Install `Pulina.sis` from the [releases](../../releases), to the phone (C:) or the memory card (D: on the 9500).
2. Start Pulina from the Desk, read the rules, type a nick and press Enter.
3. Choose an access point (WLAN or GPRS/EDGE). Pulina needs IRC out on port 6667, and HTTPS on 443 for the history.

The keys, commands and settings (`pulina.ini`) are in [readme.txt](readme.txt), which the SIS also installs.

## How the history works

chat.pulina.fi speaks only TLS 1.2 with ECDHE-ECDSA and AES-GCM or ChaCha20-Poly1305. The 9500's own TLS stack is from 2004 and can't do any of that, so Pulina brings [BearSSL 0.6](https://bearssl.org).

- **`pulhttps.c`** makes one HTTPS GET over BearSSL. It works as a byte pump: the caller moves the bytes. The same code runs in `PulinaTls.exe` on the phone and in the PC test (`tests/history_fetch.c`).
- **Certificates** are checked against three roots built into `anchors.c` (ISRG Root X1 and X2, Let's Encrypt Root YE) and against the phone's clock.
- **`PulinaTls.exe`** runs beside the app on the access point the IRC link uses. It writes `history.json`, and the C core (`pulcore.c`) merges it into the chat.
- **When it fails,** the app shows the step where it stopped, for example `Historiaa ei saatu: aikakatkaisu [tcp -33]`. The step comes from the last line of `history.log`.

## Found on the way

- **Why an EXE.** The SDK's GCC 2.9 puts const data that holds addresses, such as BearSSL's tables of function pointers, into `.data`. petran refuses an app DLL with any of it: "Dll 'PULINA[01000A2A].APP' has initialised data". An EXE may have such data. It also gets its own 32 KB stack for the elliptic-curve maths. `tools/check_bearssl.sh` counts these tables on a PC before a VM build.
- **The loader parses the command line.** Symbian 7.0s parses a new process's command line as a file name. `/backlog?limit=300` on it panicked the phone's LoaderThread (FSCLIENT panic 25, raised in `TParsePtrC`), and `RProcess::Create` returned -15. Now `PulinaTls.exe` starts with an empty command line and reads its orders from `history.req`.
- **`TParsePtrC` only points at its input.** `TParsePtrC p(me.FileName())` points at a temporary, and every path built from it gave `KErrBadName` (-28).

## Building

On a Windows 2000 VM with the Series 80 v2.0 SDK, put the folder at `\Pulina9500` on the SDK's drive and run:

```
bldmake bldfiles
abld build armi urel        (builds Pulina.app and PulinaTls.exe)
makesis Pulina.pkg
```

`Pulina.pkg` is generated from `Pulina.pkg.txt` (its first lines say how). BearSSL's `inc/` and `src/` are in `tools/dl/bearssl/bearssl-0.6/`, and `PulinaTls.mmp` lists the 56 files the fetch uses.

These checks run on a PC before a VM build. They need a GCC for Windows; see `tools/hostgcc.sh`.

```
sh tools/check.sh           # the C core as GNU89, like GCC 2.9
sh tools/cppcheck.sh        # the C++ against the SDK headers
sh tools/check_bearssl.sh   # no addresses in the app's const data
sh tests/run.sh             # the core's 143 tests against a fake server
sh tests/fetch.sh           # the history from the real chat.pulina.fi
```

`py tools/make_release.py` packs the source zip and the SIS zip for a release.

## Licence

MIT, like pulina-app: see [LICENSE.txt](LICENSE.txt). The parts by others are listed in [NOTICE.txt](NOTICE.txt).

- BearSSL is Thomas Pornin's, also MIT ([BEARSSL.TXT](BEARSSL.TXT)).
- The emoji are [Twemoji](https://github.com/jdecked/twemoji) 16.0.1 graphics, © Twitter, Inc. and other contributors, under [CC-BY 4.0](https://creativecommons.org/licenses/by/4.0/). They were scaled and packed into `emoji.dat`.
