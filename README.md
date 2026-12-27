# TAME

**Tiny ARK Management Executable:** a small, fast launcher for running your own
ARK: Survival Ascended dedicated server on Windows.

![TAME with a running server](docs/tame.png)

> **Beta, version 0.9.1.** It works, but expect rough edges. See
> [what has been tested](#what-has-been-tested), and keep a copy of any world
> you care about somewhere else.

## What it does

- **Installs, starts, stops and updates** the server. Stopping saves the world first.
- **More than 400 settings** with search, so you rarely have to edit `.ini` files by hand.
- **Live server log** in colour, with a line for admin commands. Passwords are hidden.
- **Automatic world backups**, and a button to restore one.
- **Daily restarts and updates** that warn players in chat, and can ask an admin first.
- **Up to eight servers** that share one installation, each with its own world and settings.

## No third-party installs

TAME is one `.exe` of about 1 MB. It needs no .NET, Visual C++ runtime or other
third-party software, only what comes with 64-bit Windows 10 or 11.

It does include third-party code, built into the `.exe`:

- [Dear ImGui](https://github.com/ocornut/imgui) draws the window. It brings Sean
  Barrett's stb libraries (stb_rectpack, stb_textedit and stb_truetype) and the font
  ProggyForever.
- The [MinGW-w64](https://www.mingw-w64.org) and gcc runtimes are in the download from Releases.

Their licenses are in [THIRD-PARTY.txt](THIRD-PARTY.txt).

The ARK server is separate. **Install server** downloads it with Valve's SteamCMD,
and it can need [two Microsoft runtimes](#if-the-server-closes-straight-away) of its own.

## Screenshots

| Every setting, with the changed ones in colour | Search |
| --- | --- |
| ![Settings page](docs/settings.png) | ![Searching the settings for "baby"](docs/search.png) |
| **Backups** | **Scheduled restarts and updates** |
| ![Backups page](docs/backups.png) | ![Schedule page](docs/schedule.png) |
| **Ports, clusters and extra options** | |
| ![Advanced page](docs/advanced.png) | |

The server in the pictures is a made-up one.

## How light is it?

While watching one server, on one PC:

| | Memory | Processor, window open | Processor, minimised |
| --- | ---: | ---: | ---: |
| TAME | **3.8 MB** | 0.82% | **0.11%** |
| ARK Ascended Server Manager 2.4.1 | 25.5 MB | **0.47%** | 0.14% |
| ASA Server Manager 0.5.3 | 14.4 MB | 4.80% | 4.54% |

Processor use is in percent of one core. This was a single run with a stand-in for ARK's
server, on 26 December 2026, with a TAME build from shortly before 0.9.0. With no
server set up, ARK Ascended Server Manager used the least processor time: 0.04% against
TAME's 0.08%. [All results, the method and how to repeat it](docs/performance.md).

## Get started

You need 64-bit Windows 10 or 11, an NTFS drive with room for the server (11 GB
or more to download), and plenty of memory: The Island uses about 8 to 10 GB
with nobody on it.

1. Download the zip from [Releases](../../releases) and unpack it into a new
   folder, for example `C:\ArkServer`. Keep the files together.
2. Open `TAME.exe`. It isn't signed, so Windows may say that it protected your
   PC. To run it anyway, choose **More info**, then **Run anyway**.
3. Click **Install server**. This downloads SteamCMD and the server from Valve.
   If it says that files are missing, run it again.
4. Fill in a server name and an admin password, then click **Start server**.
   Allow it through the firewall when Windows asks. The first start takes a few
   minutes.

### If the server closes straight away

ARK's server, not TAME, can need two runtimes that Windows may lack. Install Microsoft's Visual C++ 2013
Redistributable (x64) and DirectX End-User Runtimes (June 2010).

### Join it

In the game, choose **Join Game**, open the **Unofficial** tab and search for
your server's name. If you set a join password, tick **Show Password Protected**.

For friends outside your home, forward **UDP 7777 and 7778** in your router to
this PC. **Do not forward the command port, TCP 27020.** It is for admin commands.

## Good to know

- Changed settings are used the next time the server starts.
- Backups and the schedule only run while TAME is open. Minimised is fine.
- Backups are on the same drive as the server, so copy them elsewhere now and then.
- Passwords are stored as plain text in `launcher-settings.ini`,
  `admin-password.txt` and ARK's own files and logs. Don't share those.
- To update TAME, close it and replace `TAME.exe`. The server can keep running.

## What has been tested

- Earlier builds have run a real ARK server on one Windows PC, with people playing.
- The automated tests cover servers, settings, backups and the schedule, with
  stand-ins for ARK and Steam. [They run on Windows](../../actions) after every change.
- Not confirmed with a real ARK server yet: several servers at once, scheduled
  updates and an admin's answers in chat, and the newest fixes that keep settings
  from being lost.

Found a problem? [Open an issue](../../issues) and say what you did, what
happened and which version you have. Remove passwords from logs before you
attach them.

## Build it yourself

Run `build.bat`. It uses Visual C++ (the Visual Studio Build Tools with "Desktop
development with C++"), or else gcc or clang from the `PATH`, and puts `TAME.exe`
in the same folder. For the tests, run `tests\build-tests.bat`, then
`tests\run-tests.bat`.

TAME is written in C, with C-style C++ where [Dear ImGui](https://github.com/ocornut/imgui)
needs it. `src/launcher.h` says what each file does.

## License

[MIT](LICENSE). The work of others that it contains is listed in
[THIRD-PARTY.txt](THIRD-PARTY.txt).

TAME is not made, endorsed or supported by Studio Wildcard or Snail Games. ARK
is their trademark.
