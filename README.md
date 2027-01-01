# The Bigs 2 Online

**The Bigs 2 (Xbox 360, 2K Sports, 2009) on PC and Linux, with online play.**

**Download: [Releases](https://github.com/Sypherx316/TheBigs2-Online/releases)** (Windows, Linux and jailbroken PS5). The PS5 source is in the [`ps5`](../../tree/ps5) branch.

This project continues
[The Bigs 2 Recompiled](https://github.com/mdomangue26/The-Bigs-2-Recompiled), the native
port by **[mdomangue26](https://github.com/mdomangue26)**, and builds on the online play work
of **[MatRanc](https://github.com/MatRanc)**. It includes the port up to version 1.7 (commit `dc2abf2`).

No game files, mods, accounts or server addresses are included. You need your own copy of the
game.

## Screenshots

<img src="screenshots/match.jpg" alt="A match on PC" width="100%">

| | |
|---|---|
| <img src="screenshots/main-menu.jpg" alt="Main menu" width="100%"><br>Main menu | <img src="screenshots/online-menu.jpg" alt="The online menu works again" width="100%"><br>The online menu works again |
| <img src="screenshots/game-room.jpg" alt="Game Room with two players" width="100%"><br>Game Room with two players | <img src="screenshots/friends.jpg" alt="Friends list (Back + X)" width="100%"><br>Friends list (Back + X) |
| <img src="screenshots/invitation.jpg" alt="Invitation to play" width="100%"><br>Invitation to play | <img src="screenshots/room.jpg" alt="Private and public rooms" width="100%"><br>Private and public rooms |
| <img src="screenshots/chat.jpg" alt="Room chat with on-screen keyboard" width="100%"><br>Room chat with on-screen keyboard | <img src="screenshots/leaderboards.jpg" alt="Leaderboards" width="100%"><br>Leaderboards |
| <img src="screenshots/stat-card.jpg" alt="STAT CARD with the player picture" width="100%"><br>STAT CARD with the player picture | <img src="screenshots/team-setup.jpg" alt="Team setup with skill points" width="100%"><br>Team setup with skill points |
| <img src="screenshots/settings.jpg" alt="Settings inside the game" width="100%"><br>Settings inside the game | |

## Thank you

- **mdomangue26** made the port: the game statically recompiled with
  [ReXGlue](https://github.com/rexglue/rexglue-sdk), running natively on Windows, Linux, Steam
  Deck and Mac, with ultrawide, 2x/3x rendering, a player editor and much more. See
  [docs/PLAYING.md](docs/PLAYING.md).
- **MatRanc** reverse engineered the game's lockstep netcode and wrote the stand-in for Xbox
  Live that makes two copies play each other. See [docs/ONLINE.md](docs/ONLINE.md).

Everything below is built on that work.

## What is new

### Settings inside the game

- The separate "Recomp Settings" menu is gone. Its options live in the game's own **OPTIONS**
  screens: Visuals, Graphics, Controls, Controller, Keyboard and Edit Player.
- Fullscreen or window switches at once, without restarting.
- **Player picture:** choose a player's photo, read from your own game files, to replace the
  "?" on online screens.

### From version 1.7 of the port

- On-screen keyboard and message boxes for the controller.
- Optional PlayStation button icons (settings menu, F4, Controls tab).

### Accounts, friends and rooms

- Online accounts instead of a launcher and environment variables.
- **SERVER OPENJAM** window inside the game (F8, or Back + X): friends, requests, invitations,
  blocking, private messages and chat rooms of up to 8, drawn with the game's own lettering.
- On-screen keyboard for controller players.
- Voice chat in rooms and matches; the right stick click switches the microphone.
- The Game Room's **Online** tab shows who is connected, **Friends List** all your friends.
- Invitations expire after 5 minutes.
- **Switch user** (end of the Friends tab): change accounts without leaving the game. Remembered
  accounts are kept in `openjam_accounts.ini` on your machine, with unencrypted passwords.
- The STAT CARD shows the player picture you chose.
- A notice at the top of the screen says when to press Back + X (F8 on a keyboard).

### The game's own online screens work again

- **QUICK MATCH** finds a friend's game or hosts one, with the original menus.
- The **LOBBY** shows the host's name.
- **STAT CARD** and **LEADERBOARDS** show real results from the server.
- Results and batting totals are saved after each match, with skill points calculated the way
  the game does it.
- Leaving a match counts against whoever left.

### Play without opening ports

If the host cannot be reached directly, the match goes through a relay on the server. Nothing
to set up on the router.

## Problems we solved

| Problem | Cause | Fix |
|---|---|---|
| The other player could not be reached over the internet | The host's router had the ports closed | A match relay that both sides dial out to |
| Internet quick match: both players ended up hosting | The server did not announce games for The Bigs 2 | Server support for The Bigs 2 |
| Changing stadium online took about 3 seconds | The online screen ignored left/right for 3 seconds | The wait is cut to a fraction of a second |
| Leaderboards dropped to one row after switching tabs | Loading your own row overwrote the table's row count | The count is kept |
| Stats were saved to the wrong player | The host was assumed to be team 1, but each player picks a side | The port finds your team from the controller |
| Online matches ran too fast | The game ran above its own 30 fps | Online is held at 30 fps |
| Crash on Roster Downloads | A Live user was set on a screen that did not expect it | Set only on the screens that need it |
| The Game Room friends panel emptied when changing tabs | The game cleared the rows and did not ask again | The friends are asked for again |
| A room created after searching was invisible to friends | The host role was fixed at search time | Creating a room makes you the host |
| Full screen could not become a window | The window was as large as the desktop | The window shrinks to show its title bar |
| Graphics page stretched on Linux | A Windows-only setting was expected | Linux shows its own row |
| Thousands of log lines per second online | An unanswered Xbox Live message | Handled quietly in the SDK |

## Status

**Seen working in game**

- A full online match over the internet through the relay, Windows against Linux (Batocera),
  with the result saved once.
- Quick match through the server, friends and the Online / Friends List tabs.
- Host name in the LOBBY, stat card, leaderboards, skill points.
- Fast stadium selection, window and fullscreen switching, player pictures in the Game Room.
- The player picture on the STAT CARD and switching accounts, on Windows and Batocera.

**Built, not confirmed in game yet**

- Abandon rule, resending a result that could not be sent, win streak.
- Results screen staying up until you press a button.
- Invitation expiry, public games, stat card of players who are not friends.
- Microphone switching with R3, and hearing voice between two real machines.

- The version 1.7 keyboard and the Back + X notice.

**Known limits**

- Online matches run at 30 fps.
- Pitching stats and walks are not recorded; doubles, triples and steals are unconfirmed.
- The account password is stored unencrypted and sent over plain HTTP.
- The Mac build has not been tried with these changes.

## Playing online

Fill in `config/openjam_online.ini` (created on the first run) with `server`, `port`, `user`
and `password`. Play on the **Sypherx316 server**: [open an issue](https://github.com/Sypherx316/TheBigs2-Online/issues/new) to ask for an account and the
address (they are sent in private; do not post passwords). Details: [docs/PLAYING.md](docs/PLAYING.md#online-play).

Your saved progress follows your account, so you can go on from another computer or the
console: it is checked when the game starts and uploaded while you play. When the account and
the device have different saves, you are asked which one to keep, and a copy of the local one is
made first in `sync_backup/`, next to your saves.

## Building

Follow [docs/BUILDING.md](docs/BUILDING.md), with one extra step: apply our two small SDK
changes before building the SDK.

```bash
git clone --recursive -b fix/stability-next https://github.com/mdomangue26/rexglue-sdk.git
cd rexglue-sdk
git checkout 6e78aa33ee586e214cd48422d08e5503191f7b7a
git submodule update --init --recursive
git apply /path/to/this/repository/sdk-patch/rexglue-sdk-local.patch
```

## Credits

- **[mdomangue26](https://github.com/mdomangue26)**: The Bigs 2 Recompiled.
- **[MatRanc](https://github.com/MatRanc)**: online play.
- **[kn1meR](https://github.com/kn1meR)**: The Bigs 2 Editor.
- **[Sypherx316](https://github.com/Sypherx316)**: the changes listed above.
- **[ReXGlue](https://github.com/rexglue/rexglue-sdk)**: the recompilation SDK.

The port's own code is public domain ([LICENSE](LICENSE)); the game, the fonts and the SDK keep
their own terms. Not affiliated with or endorsed by 2K Sports, MLB or Microsoft. For
preservation and educational purposes.
